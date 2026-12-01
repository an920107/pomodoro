#include "proto_handler.h"

#include <inttypes.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "cJSON.h"
#include "esp_log.h"

#include "ble_service.h"
#include "history_queue.h"
#include "pomodoro_sm.h"
#include "storage_nvs.h"
#include "todo_store.h"
#include "ui_renderer.h"

static const char *TAG = "proto";

#define TZ_OFFSET_MIN_SEC (-43200)
#define TZ_OFFSET_MAX_SEC 50400

static bool s_time_synced = false;
static int32_t s_tz_offset_sec = 0;

static bool extract_exact_int64(const cJSON *item, int64_t *out)
{
    if (!cJSON_IsNumber(item) || out == NULL) {
        return false;
    }
    double val = item->valuedouble;
    if (!isfinite(val) || floor(val) != val) {
        return false;
    }
    /* Exact integer precision boundary for IEEE 754 double is +-2^53. */
    if (val < -9007199254740992.0 || val > 9007199254740992.0) {
        return false;
    }
    *out = (int64_t)llround(val);
    return true;
}

static void send_response(int cmd, proto_err_t code, cJSON *data_obj)
{
    cJSON *data = (data_obj != NULL) ? data_obj : cJSON_CreateObject();
    cJSON *resp = cJSON_CreateObject();
    if (resp == NULL || data == NULL) {
        cJSON_Delete(data);
        cJSON_Delete(resp);
        ESP_LOGE(TAG, "k_mem exhausted while building response");
        return;
    }

    cJSON_AddNumberToObject(resp, "cmd", (double)cmd);
    cJSON_AddNumberToObject(resp, "code", (double)code);
    cJSON_AddItemToObject(resp, "data", data);

    char *json = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    if (json == NULL) {
        ESP_LOGE(TAG, "cJSON_PrintUnformatted failed");
        return;
    }

    size_t out_len = strlen(json);
    if (out_len == 0U || out_len >= PROTO_MAX_PACKET_BYTES ||
        !proto_is_printable_ascii(json, out_len)) {
        ESP_LOGE(TAG, "Response violates v1.2 limits (len=%u)", (unsigned)out_len);
        cJSON_free(json);
        return;
    }

    ESP_LOGI(TAG, "[BLE-TX] (%u B): %s", (unsigned)out_len, json);
    (void)ble_service_notify_rpc(json, out_len);
    cJSON_free(json);
}

static void send_empty_response(int cmd, proto_err_t code)
{
    send_response(cmd, code, NULL);
}

static proto_err_t handle_sync_time(const cJSON *data)
{
    const cJSON *epoch_item = cJSON_GetObjectItemCaseSensitive(data, "epoch");
    const cJSON *tz_item = cJSON_GetObjectItemCaseSensitive(data, "tz");

    int64_t epoch = 0;
    int64_t tz = 0;
    if (!extract_exact_int64(epoch_item, &epoch) ||
        !extract_exact_int64(tz_item, &tz)) {
        return ERR_INVALID_PARAM;
    }

    if (epoch < 0 || tz < TZ_OFFSET_MIN_SEC || tz > TZ_OFFSET_MAX_SEC) {
        return ERR_INVALID_PARAM;
    }

    struct timeval tv = {
        .tv_sec = (time_t)epoch,
        .tv_usec = 0,
    };
    if (settimeofday(&tv, NULL) != 0) {
        ESP_LOGW(TAG, "settimeofday failed for epoch=%" PRId64, epoch);
    }

    s_tz_offset_sec = (int32_t)tz;
    s_time_synced = true;

    ESP_LOGI(TAG, "Time synced: epoch=%" PRId64 ", tz=%" PRId32 "s",
             epoch, s_tz_offset_sec);
    return ERR_OK;
}

static proto_err_t handle_start_focus(const cJSON *data)
{
    const cJSON *todo_item = cJSON_GetObjectItemCaseSensitive(data, "todo_id");
    int64_t todo_id = 0;
    if (!extract_exact_int64(todo_item, &todo_id) ||
        todo_id < INT32_MIN || todo_id > INT32_MAX) {
        return ERR_INVALID_PARAM;
    }
    return pomodoro_sm_start_focus((int32_t)todo_id);
}

static void handle_hist_peek(int cmd)
{
    pomodoro_session_log_t log;
    proto_err_t err = history_queue_peek(&log);
    if (err != ERR_OK) {
        send_empty_response(cmd, err);
        return;
    }

    cJSON *data = cJSON_CreateObject();
    if (data == NULL) {
        send_empty_response(cmd, ERR_INVALID_JSON);
        return;
    }

    cJSON_AddNumberToObject(data, "log_id", (double)log.log_id);
    cJSON_AddNumberToObject(data, "start", (double)log.start_epoch);
    cJSON_AddNumberToObject(data, "dur", (double)log.duration_sec);
    cJSON_AddNumberToObject(data, "type", (double)log.type);
    cJSON_AddNumberToObject(data, "res", (double)log.result);
    cJSON_AddNumberToObject(data, "todo_id", (double)log.todo_id);
    send_response(cmd, ERR_OK, data);
}

static void handle_hist_ack(int cmd, const cJSON *data)
{
    const cJSON *log_id_item = cJSON_GetObjectItemCaseSensitive(data, "log_id");
    int64_t log_id = 0;
    if (!extract_exact_int64(log_id_item, &log_id) ||
        log_id < 0 || log_id > UINT32_MAX) {
        send_empty_response(cmd, ERR_INVALID_PARAM);
        return;
    }

    uint16_t remaining = 0U;
    proto_err_t err = history_queue_ack((uint32_t)log_id, &remaining);
    if (err != ERR_OK) {
        send_empty_response(cmd, err);
        return;
    }

    pomodoro_sm_on_history_changed();

    cJSON *resp_data = cJSON_CreateObject();
    if (resp_data == NULL) {
        send_empty_response(cmd, ERR_INVALID_JSON);
        return;
    }
    cJSON_AddNumberToObject(resp_data, "unsynced", (double)remaining);
    send_response(cmd, ERR_OK, resp_data);
}

static void handle_cfg_get(int cmd)
{
    pomodoro_config_t cfg;
    pomodoro_sm_get_config(&cfg);

    cJSON *data = cJSON_CreateObject();
    if (data == NULL) {
        send_empty_response(cmd, ERR_INVALID_JSON);
        return;
    }
    cJSON_AddNumberToObject(data, "focus_min", (double)cfg.focus_min);
    cJSON_AddNumberToObject(data, "break_min", (double)cfg.break_min);
    cJSON_AddBoolToObject(data, "mute", cfg.mute);
    cJSON_AddNumberToObject(data, "away_cm", (double)cfg.away_cm);
    cJSON_AddNumberToObject(data, "away_grace", (double)cfg.away_grace);
    send_response(cmd, ERR_OK, data);
}

static proto_err_t handle_cfg_set(const cJSON *data)
{
    const cJSON *focus_item = cJSON_GetObjectItemCaseSensitive(data, "focus_min");
    const cJSON *break_item = cJSON_GetObjectItemCaseSensitive(data, "break_min");
    const cJSON *mute_item = cJSON_GetObjectItemCaseSensitive(data, "mute");
    const cJSON *away_cm_item = cJSON_GetObjectItemCaseSensitive(data, "away_cm");
    const cJSON *grace_item = cJSON_GetObjectItemCaseSensitive(data, "away_grace");

    int64_t focus_min = 0;
    int64_t break_min = 0;
    int64_t away_cm = 0;
    int64_t away_grace = 0;

    if (!extract_exact_int64(focus_item, &focus_min) ||
        !extract_exact_int64(break_item, &break_min) ||
        !cJSON_IsBool(mute_item) ||
        !extract_exact_int64(away_cm_item, &away_cm) ||
        !extract_exact_int64(grace_item, &away_grace)) {
        return ERR_INVALID_PARAM;
    }

    if (focus_min < PROTO_FOCUS_MIN_MIN || focus_min > PROTO_FOCUS_MIN_MAX ||
        break_min < PROTO_BREAK_MIN_MIN || break_min > PROTO_BREAK_MIN_MAX ||
        away_cm < PROTO_AWAY_CM_MIN || away_cm > PROTO_AWAY_CM_MAX ||
        away_grace < PROTO_AWAY_GRACE_MIN || away_grace > PROTO_AWAY_GRACE_MAX) {
        return ERR_INVALID_PARAM;
    }

    pomodoro_config_t next_cfg = {
        .focus_min = (uint16_t)focus_min,
        .break_min = (uint16_t)break_min,
        .mute = cJSON_IsTrue(mute_item) ? true : false,
        .away_cm = (uint16_t)away_cm,
        .away_grace = (uint16_t)away_grace,
    };

    pomodoro_sm_set_config(&next_cfg);
    (void)storage_nvs_save_config(&next_cfg);
    ui_renderer_mark_dirty();
    return ERR_OK;
}

static void handle_todo_get_len(int cmd)
{
    cJSON *data = cJSON_CreateObject();
    if (data == NULL) {
        send_empty_response(cmd, ERR_INVALID_JSON);
        return;
    }
    cJSON_AddNumberToObject(data, "len", (double)todo_store_len());
    cJSON_AddNumberToObject(data, "max", (double)PROTO_MAX_TODOS);
    send_response(cmd, ERR_OK, data);
}

static void handle_todo_get(int cmd, const cJSON *data)
{
    const cJSON *idx_item = cJSON_GetObjectItemCaseSensitive(data, "i");
    int64_t idx = 0;
    if (!extract_exact_int64(idx_item, &idx) ||
        idx < INT32_MIN || idx > INT32_MAX) {
        send_empty_response(cmd, ERR_INVALID_PARAM);
        return;
    }

    pomodoro_todo_t item;
    proto_err_t err = todo_store_get((int32_t)idx, &item);
    if (err != ERR_OK) {
        send_empty_response(cmd, err);
        return;
    }

    cJSON *resp_data = cJSON_CreateObject();
    if (resp_data == NULL) {
        send_empty_response(cmd, ERR_INVALID_JSON);
        return;
    }
    cJSON_AddNumberToObject(resp_data, "i", (double)idx);
    cJSON_AddNumberToObject(resp_data, "id", (double)item.id);
    cJSON_AddStringToObject(resp_data, "t", item.title);
    cJSON_AddBoolToObject(resp_data, "d", item.done);
    send_response(cmd, ERR_OK, resp_data);
}

static void handle_todo_append(int cmd, const cJSON *data)
{
    const cJSON *title_item = cJSON_GetObjectItemCaseSensitive(data, "t");
    if (!cJSON_IsString(title_item) || title_item->valuestring == NULL) {
        send_empty_response(cmd, ERR_INVALID_PARAM);
        return;
    }

    uint8_t idx = 0U;
    uint16_t id = 0U;
    uint8_t len = 0U;
    proto_err_t err = todo_store_append(title_item->valuestring, &idx, &id, &len);
    if (err != ERR_OK) {
        send_empty_response(cmd, err);
        return;
    }

    cJSON *resp_data = cJSON_CreateObject();
    if (resp_data == NULL) {
        send_empty_response(cmd, ERR_INVALID_JSON);
        return;
    }
    cJSON_AddNumberToObject(resp_data, "i", (double)idx);
    cJSON_AddNumberToObject(resp_data, "id", (double)id);
    cJSON_AddNumberToObject(resp_data, "len", (double)len);
    send_response(cmd, ERR_OK, resp_data);
}

static proto_err_t handle_todo_update(const cJSON *data)
{
    const cJSON *idx_item = cJSON_GetObjectItemCaseSensitive(data, "i");
    int64_t idx = 0;
    if (!extract_exact_int64(idx_item, &idx) ||
        idx < INT32_MIN || idx > INT32_MAX) {
        return ERR_INVALID_PARAM;
    }
    if (idx < 0 || idx >= (int64_t)todo_store_len()) {
        return ERR_TODO_OUT_OF_RANGE;
    }

    const cJSON *title_item = cJSON_GetObjectItemCaseSensitive(data, "t");
    const cJSON *done_item = cJSON_GetObjectItemCaseSensitive(data, "d");

    const char *opt_title = NULL;
    if (title_item != NULL) {
        if (!cJSON_IsString(title_item) || title_item->valuestring == NULL) {
            return ERR_INVALID_PARAM;
        }
        opt_title = title_item->valuestring;
    }

    bool has_done = false;
    bool done_val = false;
    if (done_item != NULL) {
        if (!cJSON_IsBool(done_item)) {
            return ERR_INVALID_PARAM;
        }
        has_done = true;
        done_val = cJSON_IsTrue(done_item) ? true : false;
    }

    if (opt_title == NULL && !has_done) {
        return ERR_INVALID_PARAM;
    }

    return todo_store_update((int32_t)idx, opt_title, has_done, done_val);
}

static void handle_todo_delete(int cmd, const cJSON *data)
{
    const cJSON *idx_item = cJSON_GetObjectItemCaseSensitive(data, "i");
    int64_t idx = 0;
    if (!extract_exact_int64(idx_item, &idx) ||
        idx < INT32_MIN || idx > INT32_MAX) {
        send_empty_response(cmd, ERR_INVALID_PARAM);
        return;
    }

    uint8_t len = 0U;
    proto_err_t err = todo_store_delete((int32_t)idx, &len);
    if (err != ERR_OK) {
        send_empty_response(cmd, err);
        return;
    }

    cJSON *resp_data = cJSON_CreateObject();
    if (resp_data == NULL) {
        send_empty_response(cmd, ERR_INVALID_JSON);
        return;
    }
    cJSON_AddNumberToObject(resp_data, "len", (double)len);
    send_response(cmd, ERR_OK, resp_data);
}

static proto_err_t handle_todo_swap(const cJSON *data)
{
    const cJSON *i_item = cJSON_GetObjectItemCaseSensitive(data, "i");
    const cJSON *j_item = cJSON_GetObjectItemCaseSensitive(data, "j");
    int64_t i = 0;
    int64_t j = 0;
    if (!extract_exact_int64(i_item, &i) ||
        !extract_exact_int64(j_item, &j) ||
        i < INT32_MIN || i > INT32_MAX ||
        j < INT32_MIN || j > INT32_MAX) {
        return ERR_INVALID_PARAM;
    }
    return todo_store_swap((int32_t)i, (int32_t)j);
}

void proto_handler_init(void)
{
    s_time_synced = false;
    s_tz_offset_sec = 0;

    pomodoro_status_t init_st = {
        .state = POMODORO_STATE_IDLE,
        .remaining_sec = 0U,
        .total_sec = 0U,
        .away = false,
        .todo_id = PROTO_UNBOUND_TODO_ID,
        .unsynced_count = 0U,
    };
    proto_publish_status(&init_st, false);
}

void proto_handler_process_rpc(const char *payload, size_t len)
{
    if (payload == NULL) {
        send_empty_response(0, ERR_INVALID_JSON);
        return;
    }

    while (len > 0U && (payload[len - 1U] == '\0' ||
                        payload[len - 1U] == '\r' ||
                        payload[len - 1U] == '\n')) {
        len--;
    }

    if (len == 0U || len >= PROTO_MAX_PACKET_BYTES ||
        !proto_is_printable_ascii(payload, len)) {
        ESP_LOGW(TAG, "[BLE-RX] Invalid packet len=%u or non-ASCII", (unsigned)len);
        send_empty_response(0, ERR_INVALID_JSON);
        return;
    }

    ESP_LOGI(TAG, "[BLE-RX] (%u B): %.*s", (unsigned)len, (int)len, payload);

    cJSON *root = cJSON_ParseWithLength(payload, len);
    if (root == NULL || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        send_empty_response(0, ERR_INVALID_JSON);
        return;
    }

    const cJSON *cmd_item = cJSON_GetObjectItemCaseSensitive(root, "cmd");
    const cJSON *data_item = cJSON_GetObjectItemCaseSensitive(root, "data");
    int64_t cmd_val = 0;
    if (!extract_exact_int64(cmd_item, &cmd_val) ||
        cmd_val < INT_MIN || cmd_val > INT_MAX ||
        !cJSON_IsObject(data_item)) {
        cJSON_Delete(root);
        send_empty_response(0, ERR_INVALID_JSON);
        return;
    }

    int cmd = (int)cmd_val;
    switch (cmd) {
    case CMD_SYNC_TIME:
        send_empty_response(cmd, handle_sync_time(data_item));
        break;
    case CMD_START_FOCUS:
        send_empty_response(cmd, handle_start_focus(data_item));
        break;
    case CMD_START_BREAK:
        send_empty_response(cmd, pomodoro_sm_start_break());
        break;
    case CMD_PAUSE:
        send_empty_response(cmd, pomodoro_sm_pause());
        break;
    case CMD_RESUME:
        send_empty_response(cmd, pomodoro_sm_resume());
        break;
    case CMD_STOP:
        send_empty_response(cmd, pomodoro_sm_stop());
        break;
    case CMD_CFG_GET:
        handle_cfg_get(cmd);
        break;
    case CMD_CFG_SET:
        send_empty_response(cmd, handle_cfg_set(data_item));
        break;
    case CMD_TODO_GET_LEN:
        handle_todo_get_len(cmd);
        break;
    case CMD_TODO_GET:
        handle_todo_get(cmd, data_item);
        break;
    case CMD_TODO_APPEND:
        handle_todo_append(cmd, data_item);
        break;
    case CMD_TODO_UPDATE:
        send_empty_response(cmd, handle_todo_update(data_item));
        break;
    case CMD_TODO_DELETE:
        handle_todo_delete(cmd, data_item);
        break;
    case CMD_TODO_SWAP:
        send_empty_response(cmd, handle_todo_swap(data_item));
        break;
    case CMD_HIST_PEEK:
        handle_hist_peek(cmd);
        break;
    case CMD_HIST_ACK:
        handle_hist_ack(cmd, data_item);
        break;
    default:
        send_empty_response(cmd, ERR_UNKNOWN_CMD);
        break;
    }

    cJSON_Delete(root);
}

size_t proto_format_status_json(const pomodoro_status_t *st, char *buf, size_t buf_size)
{
    if (st == NULL || buf == NULL || buf_size == 0U) {
        return 0U;
    }

    int n = snprintf(buf, buf_size,
                     "{\"cmd\":%d,\"code\":%d,\"data\":{\"state\":%d,\"rem\":%" PRIu32
                     ",\"tot\":%" PRIu32 ",\"away\":%s,\"todo_id\":%" PRId32 ",\"unsynced\":%u}}",
                     EVT_STATUS,
                     ERR_OK,
                     (int)st->state,
                     st->remaining_sec,
                     st->total_sec,
                     st->away ? "true" : "false",
                     st->todo_id,
                     (unsigned)st->unsynced_count);
    if (n <= 0 || (size_t)n >= buf_size || (size_t)n >= PROTO_MAX_PACKET_BYTES) {
        return 0U;
    }
    return (size_t)n;
}

void proto_publish_status(const pomodoro_status_t *st, bool notify)
{
    char json[PROTO_MAX_PACKET_BYTES];
    size_t len = proto_format_status_json(st, json, sizeof(json));
    if (len == 0U) {
        ESP_LOGE(TAG, "Failed to format EVT_STATUS JSON");
        return;
    }

    if (notify) {
        (void)ble_service_notify_status(json, len);
    } else {
        ble_service_set_status_json(json, len);
    }
    ui_renderer_mark_dirty();
}

bool proto_is_time_synced(void)
{
    return s_time_synced;
}

int64_t proto_get_unix_epoch(void)
{
    if (!s_time_synced) {
        return 0;
    }
    time_t now = time(NULL);
    return (now > 0) ? (int64_t)now : 0;
}

int32_t proto_get_tz_offset(void)
{
    return s_tz_offset_sec;
}
