#include "ble_service.h"

#include <stdint.h>
#include <string.h>

#include "esp_log.h"
#include "host/ble_att.h"
#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "host/util/util.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"

#include "k_mem.h"
#include "k_port.h"
#include "k_ringbuf.h"
#include "k_sched.h"
#include "protocol.h"

static const char *TAG = "ble_service";

#define BLE_RPC_MAX_WRITE_LEN 240U

static const ble_uuid128_t s_svc_uuid =
    BLE_UUID128_INIT(PROTO_UUID128_SERVICE_BYTES);
static const ble_uuid128_t s_rpc_chr_uuid =
    BLE_UUID128_INIT(PROTO_UUID128_RPC_BYTES);
static const ble_uuid128_t s_status_chr_uuid =
    BLE_UUID128_INIT(PROTO_UUID128_STATUS_BYTES);

static uint8_t s_own_addr_type = BLE_OWN_ADDR_PUBLIC;
static uint16_t s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_rpc_val_handle = 0U;
static uint16_t s_status_val_handle = 0U;
static bool s_rpc_notify_enabled = false;
static bool s_status_notify_enabled = false;

static char s_status_json[PROTO_MAX_PACKET_BYTES] =
    "{\"cmd\":1,\"code\":0,\"data\":{\"state\":0,\"rem\":0,\"tot\":0,\"away\":false,\"todo_id\":-1,\"unsynced\":0}}";
static size_t s_status_json_len = 0U;

static void ble_start_advertising(void);
static int ble_gap_event_cb(struct ble_gap_event *event, void *arg);

static int gatt_chr_access_cb(uint16_t conn_handle,
                              uint16_t attr_handle,
                              struct ble_gatt_access_ctxt *ctxt,
                              void *arg)
{
    (void)conn_handle;
    (void)arg;

    if (attr_handle == s_rpc_val_handle && ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint16_t pkt_len = OS_MBUF_PKTLEN(ctxt->om);
        if (pkt_len > BLE_RPC_MAX_WRITE_LEN) {
            ESP_LOGW(TAG, "Rejecting oversized RPC write (%u bytes)", (unsigned)pkt_len);
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        }

        char *buf = (char *)k_mem_alloc((size_t)pkt_len + 1U);
        if (buf == NULL) {
            ESP_LOGE(TAG, "k_mem_alloc failed for RPC RX (%u bytes)", (unsigned)pkt_len);
            return BLE_ATT_ERR_INSUFFICIENT_RES;
        }

        uint16_t copied = 0U;
        if (pkt_len > 0U) {
            int rc = ble_hs_mbuf_to_flat(ctxt->om, buf, pkt_len, &copied);
            if (rc != 0) {
                k_mem_free(buf);
                return BLE_ATT_ERR_UNLIKELY;
            }
        }
        buf[copied] = '\0';

        k_event_t evt = {
            .type = K_EVT_BLE_RPC_RX,
            .arg0 = (int32_t)copied,
            .ptr = buf,
        };
        if (!k_sched_post_event(&evt)) {
            ESP_LOGE(TAG, "Event queue full, dropping RPC RX");
            k_mem_free(buf);
            return BLE_ATT_ERR_INSUFFICIENT_RES;
        }
        return 0;
    }

    if (attr_handle == s_status_val_handle && ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        char local_buf[PROTO_MAX_PACKET_BYTES];
        size_t local_len = 0U;

        k_port_enter_critical();
        local_len = s_status_json_len;
        if (local_len >= sizeof(local_buf)) {
            local_len = sizeof(local_buf) - 1U;
        }
        if (local_len > 0U) {
            memcpy(local_buf, s_status_json, local_len);
        }
        k_port_exit_critical();

        int rc = os_mbuf_append(ctxt->om, local_buf, (uint16_t)local_len);
        return (rc == 0) ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }

    return BLE_ATT_ERR_UNLIKELY;
}

static const struct ble_gatt_svc_def s_gatt_svcs[] = {
    {
        .type = BLE_GATT_SVC_TYPE_PRIMARY,
        .uuid = &s_svc_uuid.u,
        .characteristics = (struct ble_gatt_chr_def[]) {
            {
                .uuid = &s_rpc_chr_uuid.u,
                .access_cb = gatt_chr_access_cb,
                .flags = BLE_GATT_CHR_F_WRITE |
                         BLE_GATT_CHR_F_WRITE_NO_RSP |
                         BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &s_rpc_val_handle,
            },
            {
                .uuid = &s_status_chr_uuid.u,
                .access_cb = gatt_chr_access_cb,
                .flags = BLE_GATT_CHR_F_READ |
                         BLE_GATT_CHR_F_NOTIFY,
                .val_handle = &s_status_val_handle,
            },
            {
                0, /* Terminator */
            },
        },
    },
    {
        0, /* Terminator */
    },
};

static void ble_start_advertising(void)
{
    if (ble_gap_adv_active()) {
        return;
    }

    /* Primary ADV data: Flags (3B) + 128-bit Service UUID (18B) = 21B (<= 31B) */
    struct ble_hs_adv_fields fields;
    memset(&fields, 0, sizeof(fields));
    fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
    fields.uuids128 = &s_svc_uuid;
    fields.num_uuids128 = 1U;
    fields.uuids128_is_complete = 1U;

    int rc = ble_gap_adv_set_fields(&fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_set_fields failed: rc=%d", rc);
        return;
    }

    /* Scan Response data: Complete Name "SmartPomodoro" (15B) + TX Power (3B) = 18B (<= 31B) */
    struct ble_hs_adv_fields rsp_fields;
    memset(&rsp_fields, 0, sizeof(rsp_fields));
    const char *name = ble_svc_gap_device_name();
    rsp_fields.name = (const uint8_t *)name;
    rsp_fields.name_len = (uint8_t)strlen(name);
    rsp_fields.name_is_complete = 1U;
    rsp_fields.tx_pwr_lvl_is_present = 1U;
    rsp_fields.tx_pwr_lvl = BLE_HS_ADV_TX_PWR_LVL_AUTO;

    rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_rsp_set_fields failed: rc=%d", rc);
        return;
    }

    struct ble_gap_adv_params adv_params;
    memset(&adv_params, 0, sizeof(adv_params));
    adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
    adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

    rc = ble_gap_adv_start(s_own_addr_type, NULL, BLE_HS_FOREVER,
                           &adv_params, ble_gap_event_cb, NULL);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gap_adv_start failed: rc=%d", rc);
        return;
    }

    ESP_LOGI(TAG, "BLE advertising started as '%s'", name);
}

static int ble_gap_event_cb(struct ble_gap_event *event, void *arg)
{
    (void)arg;

    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status == 0) {
            k_port_enter_critical();
            s_conn_handle = event->connect.conn_handle;
            s_rpc_notify_enabled = false;
            s_status_notify_enabled = false;
            k_port_exit_critical();

            ESP_LOGI(TAG, "BLE connected (conn_handle=%u)", (unsigned)event->connect.conn_handle);
            k_event_t evt = {
                .type = K_EVT_BLE_CONNECTED,
                .arg0 = (int32_t)event->connect.conn_handle,
            };
            (void)k_sched_post_event(&evt);
        } else {
            ESP_LOGW(TAG, "BLE connect failed (status=%d), restarting adv",
                     event->connect.status);
            ble_start_advertising();
        }
        return 0;

    case BLE_GAP_EVENT_DISCONNECT:
        k_port_enter_critical();
        s_conn_handle = BLE_HS_CONN_HANDLE_NONE;
        s_rpc_notify_enabled = false;
        s_status_notify_enabled = false;
        k_port_exit_critical();

        ESP_LOGI(TAG, "BLE disconnected (reason=%d), restarting adv",
                 event->disconnect.reason);
        k_event_t evt = {
            .type = K_EVT_BLE_DISCONNECTED,
            .arg0 = (int32_t)event->disconnect.reason,
        };
        (void)k_sched_post_event(&evt);
        ble_start_advertising();
        return 0;

    case BLE_GAP_EVENT_ADV_COMPLETE:
        ESP_LOGI(TAG, "BLE adv complete (reason=%d)", event->adv_complete.reason);
        if (!ble_service_is_connected()) {
            ble_start_advertising();
        }
        return 0;

    case BLE_GAP_EVENT_SUBSCRIBE:
        k_port_enter_critical();
        if (event->subscribe.attr_handle == s_rpc_val_handle) {
            s_rpc_notify_enabled = (event->subscribe.cur_notify != 0U);
        } else if (event->subscribe.attr_handle == s_status_val_handle) {
            s_status_notify_enabled = (event->subscribe.cur_notify != 0U);
        }
        k_port_exit_critical();

        ESP_LOGI(TAG, "BLE subscribe attr=%u cur_notify=%u",
                 (unsigned)event->subscribe.attr_handle,
                 (unsigned)event->subscribe.cur_notify);
        return 0;

    case BLE_GAP_EVENT_MTU:
        ESP_LOGI(TAG, "BLE MTU updated: conn_handle=%u mtu=%u",
                 (unsigned)event->mtu.conn_handle,
                 (unsigned)event->mtu.value);
        return 0;

    default:
        return 0;
    }
}

static void ble_on_reset(int reason)
{
    ESP_LOGW(TAG, "NimBLE host reset (reason=%d)", reason);
}

static void ble_on_sync(void)
{
    int rc = ble_hs_util_ensure_addr(0);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_util_ensure_addr failed: rc=%d", rc);
        return;
    }

    rc = ble_hs_id_infer_auto(0, &s_own_addr_type);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_hs_id_infer_auto failed: rc=%d", rc);
        return;
    }

    uint8_t addr[6] = {0};
    if (ble_hs_id_copy_addr(s_own_addr_type, addr, NULL) == 0) {
        ESP_LOGI(TAG, "BLE MAC: %02X:%02X:%02X:%02X:%02X:%02X",
                 addr[5], addr[4], addr[3], addr[2], addr[1], addr[0]);
    }

    ble_start_advertising();
}

static void ble_host_task(void *param)
{
    (void)param;
    ESP_LOGI(TAG, "NimBLE host task started");
    nimble_port_run();
    nimble_port_freertos_deinit();
}

static bool send_notify_internal(uint16_t val_handle, bool is_rpc, const char *json, size_t len)
{
    if (json == NULL || len == 0U || len >= PROTO_MAX_PACKET_BYTES) {
        return false;
    }

    uint16_t conn = BLE_HS_CONN_HANDLE_NONE;
    bool subscribed = false;

    k_port_enter_critical();
    conn = s_conn_handle;
    subscribed = is_rpc ? s_rpc_notify_enabled : s_status_notify_enabled;
    k_port_exit_critical();

    if (conn == BLE_HS_CONN_HANDLE_NONE || !subscribed) {
        return false;
    }

    struct os_mbuf *om = ble_hs_mbuf_from_flat(json, (uint16_t)len);
    if (om == NULL) {
        ESP_LOGE(TAG, "ble_hs_mbuf_from_flat failed");
        return false;
    }

    /* ble_gatts_notify_custom() always consumes om, even on failure. */
    int rc = ble_gatts_notify_custom(conn, val_handle, om);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_gatts_notify_custom failed (handle=%u rc=%d)",
                 (unsigned)val_handle, rc);
        return false;
    }
    return true;
}

bool ble_service_init(void)
{
    k_port_enter_critical();
    s_status_json_len = strlen(s_status_json);
    k_port_exit_critical();

    esp_err_t ret = nimble_port_init();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "nimble_port_init failed: %s", esp_err_to_name(ret));
        return false;
    }

    ble_hs_cfg.reset_cb = ble_on_reset;
    ble_hs_cfg.sync_cb = ble_on_sync;

    ble_svc_gap_init();
    ble_svc_gatt_init();

    int rc = ble_gatts_count_cfg(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_count_cfg failed: rc=%d", rc);
        return false;
    }

    rc = ble_gatts_add_svcs(s_gatt_svcs);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_gatts_add_svcs failed: rc=%d", rc);
        return false;
    }

    rc = ble_svc_gap_device_name_set(PROTO_DEVICE_NAME_DEFAULT);
    if (rc != 0) {
        ESP_LOGE(TAG, "ble_svc_gap_device_name_set failed: rc=%d", rc);
        return false;
    }

    rc = ble_att_set_preferred_mtu(PROTO_TARGET_MTU);
    if (rc != 0) {
        ESP_LOGW(TAG, "ble_att_set_preferred_mtu(%d) failed: rc=%d", PROTO_TARGET_MTU, rc);
    }

    nimble_port_freertos_init(ble_host_task);
    return true;
}

bool ble_service_is_connected(void)
{
    k_port_enter_critical();
    bool connected = (s_conn_handle != BLE_HS_CONN_HANDLE_NONE);
    k_port_exit_critical();
    return connected;
}

bool ble_service_notify_rpc(const char *json, size_t len)
{
    return send_notify_internal(s_rpc_val_handle, true, json, len);
}

void ble_service_set_status_json(const char *json, size_t len)
{
    if (json == NULL || len == 0U || len >= PROTO_MAX_PACKET_BYTES) {
        return;
    }
    k_port_enter_critical();
    memcpy(s_status_json, json, len);
    s_status_json[len] = '\0';
    s_status_json_len = len;
    k_port_exit_critical();
}

bool ble_service_notify_status(const char *json, size_t len)
{
    ble_service_set_status_json(json, len);
    return send_notify_internal(s_status_val_handle, false, json, len);
}
