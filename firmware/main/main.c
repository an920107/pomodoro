#include <inttypes.h>
#include <stdio.h>

#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"

#include "app_config.h"
#include "ble_service.h"
#include "history_queue.h"
#include "k_mem.h"
#include "k_ringbuf.h"
#include "k_sched.h"
#include "k_selftest.h"
#include "pomodoro_sm.h"
#include "proto_handler.h"
#include "protocol.h"
#include "storage_nvs.h"
#include "todo_store.h"

static const char *TAG = "pomodoro_main";

static void init_nvs_flash(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS partition needs erase (err=0x%x), erasing...", ret);
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
}

static void log_boot_banner(void)
{
    esp_chip_info_t chip_info;
    uint32_t flash_size_bytes = 0;

    esp_chip_info(&chip_info);
    if (esp_flash_get_size(NULL, &flash_size_bytes) != ESP_OK) {
        flash_size_bytes = 0;
    }

    ESP_LOGI(TAG, "========================================");
    ESP_LOGI(TAG, "Smart Pomodoro Firmware v%s (Proto v%s)",
             POMODORO_FW_VERSION, POMODORO_PROTO_VERSION);
    ESP_LOGI(TAG, "Device Name: %s | Target MTU: %d",
             PROTO_DEVICE_NAME_DEFAULT, PROTO_TARGET_MTU);
    ESP_LOGI(TAG, "Chip: %s | Cores: %d | Rev: v%d.%d | Flash: %" PRIu32 " MB",
             CONFIG_IDF_TARGET,
             chip_info.cores,
             chip_info.revision / 100,
             chip_info.revision % 100,
             flash_size_bytes / (1024U * 1024U));
    ESP_LOGI(TAG, "Free Heap: %" PRIu32 " bytes", esp_get_free_heap_size());
    ESP_LOGI(TAG, "Display: %s | Sensor: %s",
             APP_DISPLAY_DRIVER_NAME, APP_SENSOR_DRIVER_NAME);
    ESP_LOGI(TAG, "GPIO I2C(SDA=%d, SCL=%d) | SPI_OLED(MOSI=%d, SCLK=%d, CS=%d, DC=%d, RST=%d)",
             APP_GPIO_I2C_SDA, APP_GPIO_I2C_SCL,
             APP_GPIO_OLED_MOSI, APP_GPIO_OLED_SCLK,
             APP_GPIO_OLED_CS, APP_GPIO_OLED_DC, APP_GPIO_OLED_RST);
    ESP_LOGI(TAG, "GPIO IO(LED=%d, BUZ=%d[%s], BTN=%d[active_low=%d])",
             APP_GPIO_LED, APP_GPIO_BUZZER,
             APP_BUZZER_PASSIVE ? "PWM" : "ACTIVE",
             APP_GPIO_BUTTON, APP_BUTTON_ACTIVE_LOW);
    ESP_LOGI(TAG, "========================================");
}

static void on_todos_changed(void)
{
    (void)storage_nvs_save_todos();
}

static void on_history_changed(void)
{
    (void)storage_nvs_save_history();
}

static void evt_dispatch_task(void *arg)
{
    (void)arg;
    k_event_t evt;
    while (k_sched_pop_event(&evt)) {
        switch (evt.type) {
        case K_EVT_BLE_CONNECTED:
            ESP_LOGI(TAG, "Event: BLE connected (handle=%" PRId32 ")", evt.arg0);
            break;
        case K_EVT_BLE_DISCONNECTED:
            ESP_LOGI(TAG, "Event: BLE disconnected (reason=%" PRId32 ")", evt.arg0);
            break;
        case K_EVT_BLE_RPC_RX:
            proto_handler_process_rpc((const char *)evt.ptr, (size_t)evt.arg0);
            k_mem_free(evt.ptr);
            break;
        case K_EVT_SENSOR_AWAY:
            pomodoro_sm_on_away_changed(true);
            break;
        case K_EVT_SENSOR_PRESENT:
            pomodoro_sm_on_away_changed(false);
            break;
        default:
            break;
        }
    }
}

static void timer_1hz_task(void *arg)
{
    (void)arg;
    pomodoro_sm_on_tick_1s();
}

#if APP_KERNEL_MONITOR_LOG
static void kernel_monitor_task(void *arg)
{
    (void)arg;
    pomodoro_status_t st;
    pomodoro_sm_get_status(&st);

    ESP_LOGI(TAG, "Status: ble=%s sync=%s state=%d rem=%" PRIu32 "/%" PRIu32 " unsynced=%u",
             ble_service_is_connected() ? "CONNECTED" : "ADVERTISING",
             proto_is_time_synced() ? "YES" : "NO",
             (int)st.state, st.remaining_sec, st.total_sec,
             (unsigned)st.unsynced_count);
    k_sched_dump_stats();
    k_mem_dump_stats();
}
#endif

void app_main(void)
{
    init_nvs_flash();
    log_boot_banner();

    k_mem_init();
    k_mem_install_cjson_hooks();

#if APP_KERNEL_SELFTEST
    if (!k_selftest_run_all()) {
        ESP_LOGE(TAG, "Mini-Kernel self-test failed!");
    }
#endif

    k_sched_init();

    k_task_id_t evt_id = k_sched_add_task(
        "evt_dispatch", evt_dispatch_task, NULL, K_PRIO_CRITICAL, 0U);
    k_sched_set_event_task(evt_id);

    k_task_id_t timer_id = k_sched_add_task(
        "timer_1hz", timer_1hz_task, NULL, K_PRIO_HIGH, 1000U);

#if APP_KERNEL_MONITOR_LOG
    (void)k_sched_add_task(
        "k_monitor", kernel_monitor_task, NULL, K_PRIO_LOW, 10000U);
#endif

    proto_handler_init();
    history_queue_init();
    todo_store_init();
    pomodoro_sm_init(timer_id);

#if APP_KERNEL_SELFTEST
    if (!pomodoro_sm_selftest()) {
        ESP_LOGE(TAG, "Pomodoro SM self-test failed!");
    }
    if (!todo_store_selftest()) {
        ESP_LOGE(TAG, "To-Do store self-test failed!");
    }
#endif

    /* Load persisted user state AFTER self-tests so NVS is never overwritten. */
    pomodoro_config_t cfg;
    if (storage_nvs_load_config(&cfg)) {
        pomodoro_sm_set_config(&cfg);
    }
    (void)storage_nvs_load_todos();
    (void)storage_nvs_load_history();
    pomodoro_sm_refresh_status(false);

    /* Attach NVS persistence callbacks only after initial load completes. */
    todo_store_set_change_cb(on_todos_changed);
    history_queue_set_change_cb(on_history_changed);

    if (!ble_service_init()) {
        ESP_LOGE(TAG, "BLE service init failed!");
    }

    k_sched_run();
}
