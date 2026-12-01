#include "display_oled.h"

#include <stdio.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

#include "app_config.h"
#include "font5x7.h"
#include "sensor_vl53.h"

static const char *TAG = "display_oled";

static uint8_t s_fb[OLED_WIDTH * OLED_PAGES];
static bool s_ready = false;

#if defined(CONFIG_POMODORO_DISPLAY_SSD1309_SPI)

static spi_device_handle_t s_spi_dev = NULL;
static DMA_ATTR uint8_t s_spi_tx_buf[OLED_WIDTH];

static esp_err_t oled_send_cmd(uint8_t cmd)
{
    gpio_set_level(APP_GPIO_OLED_DC, 0);
    s_spi_tx_buf[0] = cmd;
    spi_transaction_t t = {
        .length = 8U,
        .tx_buffer = s_spi_tx_buf,
    };
    return spi_device_polling_transmit(s_spi_dev, &t);
}

static esp_err_t oled_send_data(const uint8_t *data, size_t len)
{
    if (len == 0U || len > sizeof(s_spi_tx_buf)) {
        return ESP_ERR_INVALID_ARG;
    }
    gpio_set_level(APP_GPIO_OLED_DC, 1);
    memcpy(s_spi_tx_buf, data, len);
    spi_transaction_t t = {
        .length = len * 8U,
        .tx_buffer = s_spi_tx_buf,
    };
    return spi_device_polling_transmit(s_spi_dev, &t);
}

static bool oled_hw_init(void)
{
    gpio_config_t io_cfg = {
        .pin_bit_mask = (1ULL << APP_GPIO_OLED_DC) | (1ULL << APP_GPIO_OLED_RST),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io_cfg));

    /* Hardware reset pulse */
    gpio_set_level(APP_GPIO_OLED_DC, 0);
    gpio_set_level(APP_GPIO_OLED_RST, 0);
    esp_rom_delay_us(20000U);
    gpio_set_level(APP_GPIO_OLED_RST, 1);
    esp_rom_delay_us(20000U);

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = APP_GPIO_OLED_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = APP_GPIO_OLED_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 256,
    };
    esp_err_t err = spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(err));
        return false;
    }

    spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = 4000000,
        .mode = 0,
        .spics_io_num = APP_GPIO_OLED_CS,
        .queue_size = 1,
    };
    err = spi_bus_add_device(SPI2_HOST, &dev_cfg, &s_spi_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_add_device failed: %s", esp_err_to_name(err));
        return false;
    }

    static const uint8_t init_cmds[] = {
        0xAE,       /* Display OFF */
        0xD5, 0x80, /* Display clock divide */
        0xA8, 0x3F, /* Multiplex 1/64 */
        0xD3, 0x00, /* Display offset = 0 */
        0x40,       /* Start line = 0 */
        0xA1,       /* Segment remap (normal) */
        0xC8,       /* COM scan dec (top-to-bottom) */
        0xDA, 0x12, /* COM pins sequential/alt */
        0x81, 0xCF, /* Contrast */
        0xD9, 0xF1, /* Pre-charge period */
        0xDB, 0x40, /* VCOMH deselect */
        0x20, 0x02, /* Page addressing mode */
        0xA4,       /* Resume RAM display */
        0xA6,       /* Normal display (not inverted) */
        0xAF,       /* Display ON */
    };

    for (size_t i = 0U; i < sizeof(init_cmds); i++) {
        if (oled_send_cmd(init_cmds[i]) != ESP_OK) {
            ESP_LOGE(TAG, "SSD1309 init cmd failed at idx=%u", (unsigned)i);
            return false;
        }
    }

    ESP_LOGI(TAG, "SSD1309 SPI OLED ready (MOSI=%d SCLK=%d CS=%d DC=%d RST=%d)",
             APP_GPIO_OLED_MOSI, APP_GPIO_OLED_SCLK, APP_GPIO_OLED_CS,
             APP_GPIO_OLED_DC, APP_GPIO_OLED_RST);
    return true;
}

#elif defined(CONFIG_POMODORO_DISPLAY_SSD1306_I2C)

static i2c_master_dev_handle_t s_i2c_oled = NULL;

static esp_err_t oled_send_cmd(uint8_t cmd)
{
    uint8_t buf[2] = {0x00U, cmd};
    return i2c_master_transmit(s_i2c_oled, buf, sizeof(buf), 20);
}

static esp_err_t oled_send_data(const uint8_t *data, size_t len)
{
    if (len == 0U || len > OLED_WIDTH) {
        return ESP_ERR_INVALID_ARG;
    }
    uint8_t buf[OLED_WIDTH + 1];
    buf[0] = 0x40U;
    memcpy(&buf[1], data, len);
    return i2c_master_transmit(s_i2c_oled, buf, len + 1U, 30);
}

static bool oled_hw_init(void)
{
    i2c_master_bus_handle_t bus = sensor_vl53_get_i2c_bus();
    if (bus == NULL) {
        i2c_master_bus_config_t bus_cfg = {
            .i2c_port = -1,
            .sda_io_num = APP_GPIO_I2C_SDA,
            .scl_io_num = APP_GPIO_I2C_SCL,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .flags = {.enable_internal_pullup = 1},
        };
        if (i2c_new_master_bus(&bus_cfg, &bus) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to create I2C bus for SSD1306");
            return false;
        }
    }

    uint16_t addr = 0x3CU;
    if (i2c_master_probe(bus, 0x3CU, 30) != ESP_OK) {
        if (i2c_master_probe(bus, 0x3DU, 30) == ESP_OK) {
            addr = 0x3DU;
        } else {
            ESP_LOGW(TAG, "SSD1306 not found at 0x3C/0x3D");
            return false;
        }
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 400000U,
    };
    if (i2c_master_bus_add_device(bus, &dev_cfg, &s_i2c_oled) != ESP_OK) {
        return false;
    }

    static const uint8_t init_cmds[] = {
        0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
        0x8D, 0x14, 0x20, 0x02, 0xA1, 0xC8, 0xDA, 0x12,
        0x81, 0xCF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF,
    };
    for (size_t i = 0U; i < sizeof(init_cmds); i++) {
        if (oled_send_cmd(init_cmds[i]) != ESP_OK) {
            return false;
        }
    }

    ESP_LOGI(TAG, "SSD1306 I2C OLED ready at 0x%02X", (unsigned)addr);
    return true;
}

#else

static esp_err_t oled_send_cmd(uint8_t cmd)
{
    (void)cmd;
    return ESP_OK;
}

static esp_err_t oled_send_data(const uint8_t *data, size_t len)
{
    (void)data;
    (void)len;
    return ESP_OK;
}

static bool oled_hw_init(void)
{
    ESP_LOGI(TAG, "OLED display disabled (NONE)");
    return false;
}

#endif

bool display_oled_init(void)
{
    display_oled_clear();
    s_ready = oled_hw_init();
    if (s_ready) {
        display_oled_flush();
    }
    return s_ready;
}

bool display_oled_is_ready(void)
{
    return s_ready;
}

void display_oled_clear(void)
{
    memset(s_fb, 0, sizeof(s_fb));
}

void display_oled_set_pixel(int x, int y, bool on)
{
    if (x < 0 || x >= OLED_WIDTH || y < 0 || y >= OLED_HEIGHT) {
        return;
    }
    size_t idx = (size_t)((y / 8) * OLED_WIDTH + x);
    uint8_t mask = (uint8_t)(1U << (y & 7));
    if (on) {
        s_fb[idx] |= mask;
    } else {
        s_fb[idx] &= (uint8_t)~mask;
    }
}

void display_oled_draw_hline(int x, int y, int w, bool on)
{
    for (int dx = 0; dx < w; dx++) {
        display_oled_set_pixel(x + dx, y, on);
    }
}

void display_oled_draw_rect(int x, int y, int w, int h, bool on)
{
    if (w <= 0 || h <= 0) {
        return;
    }
    display_oled_draw_hline(x, y, w, on);
    display_oled_draw_hline(x, y + h - 1, w, on);
    for (int dy = 1; dy < h - 1; dy++) {
        display_oled_set_pixel(x, y + dy, on);
        display_oled_set_pixel(x + w - 1, y + dy, on);
    }
}

void display_oled_fill_rect(int x, int y, int w, int h, bool on)
{
    for (int dy = 0; dy < h; dy++) {
        display_oled_draw_hline(x, y + dy, w, on);
    }
}

void display_oled_draw_char(int x, int y, char c, uint8_t scale, bool on)
{
    if (scale == 0U) {
        scale = 1U;
    }
    uint8_t uc = (uint8_t)c;
    if (uc < 0x20U || uc > 0x7EU) {
        uc = (uint8_t)'?';
    }
    const uint8_t *glyph = k_font5x7[uc - 0x20U];

    for (uint8_t col = 0U; col < 5U; col++) {
        uint8_t col_bits = glyph[col];
        for (uint8_t row = 0U; row < 7U; row++) {
            if ((col_bits & (1U << row)) != 0U) {
                if (scale == 1U) {
                    display_oled_set_pixel(x + (int)col, y + (int)row, on);
                } else {
                    display_oled_fill_rect(x + (int)(col * scale),
                                           y + (int)(row * scale),
                                           (int)scale,
                                           (int)scale,
                                           on);
                }
            }
        }
    }
}

void display_oled_draw_text(int x, int y, const char *str, uint8_t scale, bool on)
{
    if (str == NULL) {
        return;
    }
    if (scale == 0U) {
        scale = 1U;
    }
    int step = 6 * (int)scale;
    int cursor = x;
    while (*str != '\0') {
        display_oled_draw_char(cursor, y, *str, scale, on);
        cursor += step;
        str++;
    }
}

void display_oled_draw_big_time(int x, int y, uint32_t total_sec)
{
    uint32_t mins = total_sec / 60U;
    uint32_t secs = total_sec % 60U;

    if (mins >= 100U) {
        /* 3-digit minutes (e.g. 120:00) rendered at scale=3 to stay within 128px */
        char buf[12];
        snprintf(buf, sizeof(buf), "%03u:%02u", (unsigned)mins, (unsigned)secs);
        display_oled_draw_text(x, y + 3, buf, 3U, true);
        return;
    }

    char d0 = (char)('0' + (mins / 10U));
    char d1 = (char)('0' + (mins % 10U));
    char d2 = (char)('0' + (secs / 10U));
    char d3 = (char)('0' + (secs % 10U));

    /* Scale 4 digits: 20x28 px each with 4 px gap, plus compact 8 px colon = 100 px */
    int cur = x;
    display_oled_draw_char(cur, y, d0, 4U, true);
    cur += 24;
    display_oled_draw_char(cur, y, d1, 4U, true);
    cur += 22;

    display_oled_fill_rect(cur, y + 7, 4, 4, true);
    display_oled_fill_rect(cur, y + 17, 4, 4, true);
    cur += 8;

    display_oled_draw_char(cur, y, d2, 4U, true);
    cur += 24;
    display_oled_draw_char(cur, y, d3, 4U, true);
}

void display_oled_flush(void)
{
    if (!s_ready) {
        return;
    }

    for (uint8_t page = 0U; page < OLED_PAGES; page++) {
        (void)oled_send_cmd((uint8_t)(0xB0U | page));
        (void)oled_send_cmd(0x00U);
        (void)oled_send_cmd(0x10U);
        (void)oled_send_data(&s_fb[(size_t)page * OLED_WIDTH], OLED_WIDTH);
    }
}
