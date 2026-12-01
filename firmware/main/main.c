#include <inttypes.h>
#include <stdio.h>

#include "esp_chip_info.h"
#include "esp_flash.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"

#include "app_config.h"
#include "protocol.h"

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

void app_main(void)
{
    init_nvs_flash();
    log_boot_banner();
    ESP_LOGI(TAG, "M0 boot check complete.");
}
