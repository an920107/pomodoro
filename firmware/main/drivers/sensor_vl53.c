#include "sensor_vl53.h"

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

#include "app_config.h"
#include "protocol.h"

static const char *TAG = "sensor_vl53";

#define VL53_I2C_ADDR           0x29U
#define VL53_I2C_FREQ_HZ        100000U
#define VL53_I2C_TIMEOUT_MS     15

static i2c_master_bus_handle_t s_i2c_bus = NULL;
static i2c_master_dev_handle_t s_vl53_dev = NULL;
static vl53_model_t s_model = VL53_MODEL_NONE;
static uint8_t s_l0x_stop_var = 0U;

/* =========================================================================
 * Low-level 8-bit and 16-bit register I2C helpers
 * ========================================================================= */
static esp_err_t wr_reg8(uint8_t reg, uint8_t val)
{
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_vl53_dev, buf, sizeof(buf), VL53_I2C_TIMEOUT_MS);
}

static esp_err_t wr_reg8_16(uint8_t reg, uint16_t val)
{
    uint8_t buf[3] = {reg, (uint8_t)(val >> 8), (uint8_t)(val & 0xFFU)};
    return i2c_master_transmit(s_vl53_dev, buf, sizeof(buf), VL53_I2C_TIMEOUT_MS);
}

static esp_err_t rd_reg8(uint8_t reg, uint8_t *out)
{
    return i2c_master_transmit_receive(s_vl53_dev, &reg, 1U, out, 1U, VL53_I2C_TIMEOUT_MS);
}

static esp_err_t rd_reg8_multi(uint8_t reg, uint8_t *out, size_t len)
{
    return i2c_master_transmit_receive(s_vl53_dev, &reg, 1U, out, len, VL53_I2C_TIMEOUT_MS);
}

static esp_err_t wr_reg16(uint16_t reg, uint8_t val)
{
    uint8_t buf[3] = {(uint8_t)(reg >> 8), (uint8_t)(reg & 0xFFU), val};
    return i2c_master_transmit(s_vl53_dev, buf, sizeof(buf), VL53_I2C_TIMEOUT_MS);
}

static esp_err_t wr_reg16_32(uint16_t reg, uint32_t val)
{
    uint8_t buf[6] = {
        (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFFU),
        (uint8_t)((val >> 24) & 0xFFU),
        (uint8_t)((val >> 16) & 0xFFU),
        (uint8_t)((val >> 8) & 0xFFU),
        (uint8_t)(val & 0xFFU),
    };
    return i2c_master_transmit(s_vl53_dev, buf, sizeof(buf), VL53_I2C_TIMEOUT_MS);
}

static esp_err_t rd_reg16(uint16_t reg, uint8_t *out, size_t len)
{
    uint8_t addr[2] = {(uint8_t)(reg >> 8), (uint8_t)(reg & 0xFFU)};
    return i2c_master_transmit_receive(s_vl53_dev, addr, sizeof(addr), out, len, VL53_I2C_TIMEOUT_MS);
}

/* =========================================================================
 * VL53L1X Driver (ST ULD minimal continuous mode)
 * ========================================================================= */
static const uint8_t s_l1x_default_cfg[91] = {
    0x00, /* 0x2D */
    0x00, /* 0x2E */
    0x00, /* 0x2F */
    0x01, /* 0x30 */
    0x02, /* 0x31 */
    0x00, /* 0x32 */
    0x02, /* 0x33 */
    0x08, /* 0x34 */
    0x00, /* 0x35 */
    0x08, /* 0x36 */
    0x10, /* 0x37 */
    0x01, /* 0x38 */
    0x01, /* 0x39 */
    0x00, /* 0x3A */
    0x00, /* 0x3B */
    0x00, /* 0x3C */
    0x00, /* 0x3D */
    0xFF, /* 0x3E */
    0x00, /* 0x3F */
    0x0F, /* 0x40 */
    0x00, /* 0x41 */
    0x00, /* 0x42 */
    0x00, /* 0x43 */
    0x00, /* 0x44 */
    0x00, /* 0x45 */
    0x20, /* 0x46 */
    0x0B, /* 0x47 */
    0x00, /* 0x48 */
    0x00, /* 0x49 */
    0x02, /* 0x4A */
    0x0A, /* 0x4B */
    0x21, /* 0x4C */
    0x00, /* 0x4D */
    0x00, /* 0x4E */
    0x05, /* 0x4F */
    0x00, /* 0x50 */
    0x00, /* 0x51 */
    0x00, /* 0x52 */
    0x00, /* 0x53 */
    0xC8, /* 0x54 */
    0x00, /* 0x55 */
    0x00, /* 0x56 */
    0x38, /* 0x57 */
    0xFF, /* 0x58 */
    0x01, /* 0x59 */
    0x00, /* 0x5A */
    0x08, /* 0x5B */
    0x00, /* 0x5C */
    0x00, /* 0x5D */
    0x01, /* 0x5E */
    0xCC, /* 0x5F */
    0x0F, /* 0x60 */
    0x01, /* 0x61 */
    0xF1, /* 0x62 */
    0x0D, /* 0x63 */
    0x01, /* 0x64 */
    0x68, /* 0x65 */
    0x00, /* 0x66 */
    0x80, /* 0x67 */
    0x08, /* 0x68 */
    0xB8, /* 0x69 */
    0x00, /* 0x6A */
    0x00, /* 0x6B */
    0x00, /* 0x6C */
    0x00, /* 0x6D */
    0x0F, /* 0x6E */
    0x89, /* 0x6F */
    0x00, /* 0x70 */
    0x00, /* 0x71 */
    0x00, /* 0x72 */
    0x00, /* 0x73 */
    0x00, /* 0x74 */
    0x00, /* 0x75 */
    0x00, /* 0x76 */
    0x01, /* 0x77 */
    0x0F, /* 0x78 */
    0x0D, /* 0x79 */
    0x0E, /* 0x7A */
    0x0E, /* 0x7B */
    0x00, /* 0x7C */
    0x00, /* 0x7D */
    0x02, /* 0x7E */
    0xC7, /* 0x7F */
    0xFF, /* 0x80 */
    0x9B, /* 0x81 */
    0x00, /* 0x82 */
    0x00, /* 0x83 */
    0x00, /* 0x84 */
    0x01, /* 0x85 */
    0x00, /* 0x86 */
    0x00, /* 0x87 */
};

static bool l1x_check_data_ready(bool *ready)
{
    uint8_t hv_ctrl = 0U;
    uint8_t tio_status = 0U;
    if (rd_reg16(0x0030U, &hv_ctrl, 1U) != ESP_OK ||
        rd_reg16(0x0031U, &tio_status, 1U) != ESP_OK) {
        return false;
    }
    uint8_t int_pol = ((hv_ctrl & 0x10U) == 0U) ? 1U : 0U;
    *ready = ((tio_status & 0x01U) == int_pol);
    return true;
}

static bool l1x_init(void)
{
    /* Wait up to 100ms for VL53L1X firmware boot. */
    uint8_t boot_state = 0U;
    for (int i = 0; i < 50; i++) {
        if (rd_reg16(0x00E5U, &boot_state, 1U) == ESP_OK && (boot_state & 0x01U) != 0U) {
            break;
        }
        esp_rom_delay_us(2000U);
    }

    for (uint16_t idx = 0U; idx < (uint16_t)sizeof(s_l1x_default_cfg); idx++) {
        if (wr_reg16((uint16_t)(0x002DU + idx), s_l1x_default_cfg[idx]) != ESP_OK) {
            return false;
        }
    }

    /* Trigger initial measurement to complete VHV/offset calibration. */
    if (wr_reg16(0x0087U, 0x40U) != ESP_OK) {
        return false;
    }
    for (int i = 0; i < 100; i++) {
        bool ready = false;
        if (l1x_check_data_ready(&ready) && ready) {
            break;
        }
        esp_rom_delay_us(2000U);
    }
    (void)wr_reg16(0x0086U, 0x01U); /* Clear interrupt */
    (void)wr_reg16(0x0087U, 0x00U); /* Stop ranging */
    (void)wr_reg16(0x0008U, 0x09U);
    (void)wr_reg16(0x000BU, 0x00U);

    /* Configure 100ms inter-measurement period using calibrated oscillator. */
    uint8_t osc_buf[2] = {0};
    uint16_t osc_pll = 1000U;
    if (rd_reg16(0x00DEU, osc_buf, 2U) == ESP_OK) {
        osc_pll = (uint16_t)(((uint16_t)osc_buf[0] << 8) | osc_buf[1]) & 0x03FFU;
        if (osc_pll == 0U) {
            osc_pll = 1000U;
        }
    }
    uint32_t inter_meas = (uint32_t)(((uint64_t)osc_pll * 100ULL * 1075ULL) / 1000ULL);
    if (wr_reg16_32(0x006CU, inter_meas) != ESP_OK) {
        return false;
    }

    /* Start continuous ranging (0x0087 = 0x40). */
    return (wr_reg16(0x0087U, 0x40U) == ESP_OK);
}

static bool l1x_read_cm(uint16_t *out_cm)
{
    bool ready = false;
    if (!l1x_check_data_ready(&ready) || !ready) {
        return false;
    }

    uint8_t status_byte = 0U;
    uint8_t range_buf[2] = {0};
    esp_err_t e1 = rd_reg16(0x0089U, &status_byte, 1U);
    esp_err_t e2 = rd_reg16(0x0096U, range_buf, 2U);
    (void)wr_reg16(0x0086U, 0x01U); /* Clear interrupt */

    if (e1 != ESP_OK || e2 != ESP_OK) {
        return false;
    }

    uint8_t range_status = status_byte & 0x1FU;
    uint16_t range_mm = (uint16_t)(((uint16_t)range_buf[0] << 8) | range_buf[1]);

    /* VL53L1X status 9 = RangeValid; invalid/out-of-range maps to max away cm. */
    if (range_status != 9U || range_mm == 0U || range_mm >= 3000U) {
        *out_cm = PROTO_AWAY_CM_MAX;
        return true;
    }

    uint16_t cm = (uint16_t)(range_mm / 10U);
    *out_cm = (cm > PROTO_AWAY_CM_MAX) ? PROTO_AWAY_CM_MAX : cm;
    return true;
}

/* =========================================================================
 * VL53L0X Driver (ST / Pololu minimal continuous mode)
 * ========================================================================= */
static const uint8_t s_l0x_tuning[] = {
    0xFF, 0x01, 0x00, 0x00, 0xFF, 0x00, 0x09, 0x00, 0x10, 0x00, 0x11, 0x00,
    0x24, 0x01, 0x25, 0xFF, 0x75, 0x00, 0xFF, 0x01, 0x4E, 0x2C, 0x48, 0x00,
    0x30, 0x20, 0xFF, 0x00, 0x30, 0x09, 0x54, 0x00, 0x31, 0x04, 0x32, 0x03,
    0x40, 0x83, 0x46, 0x25, 0x60, 0x00, 0x27, 0x00, 0x50, 0x06, 0x51, 0x00,
    0x52, 0x96, 0x56, 0x08, 0x57, 0x30, 0x61, 0x00, 0x62, 0x00, 0x64, 0x00,
    0x65, 0x00, 0x66, 0xA0, 0xFF, 0x01, 0x22, 0x32, 0x47, 0x14, 0x49, 0xFF,
    0x4A, 0x00, 0xFF, 0x00, 0x7A, 0x0A, 0x7B, 0x00, 0x78, 0x21, 0xFF, 0x01,
    0x23, 0x34, 0x42, 0x00, 0x44, 0xFF, 0x45, 0x26, 0x46, 0x05, 0x40, 0x40,
    0x0E, 0x06, 0x20, 0x1A, 0x43, 0x40, 0xFF, 0x00, 0x34, 0x03, 0x35, 0x44,
    0xFF, 0x01, 0x31, 0x04, 0x4B, 0x09, 0x4C, 0x05, 0x4D, 0x04, 0xFF, 0x00,
    0x44, 0x00, 0x45, 0x20, 0x47, 0x08, 0x48, 0x28, 0x67, 0x00, 0x70, 0x04,
    0x71, 0x01, 0x72, 0xFE, 0x76, 0x00, 0x77, 0x00, 0xFF, 0x01, 0x0D, 0x01,
    0xFF, 0x00, 0x80, 0x01, 0x01, 0xF8, 0xFF, 0x01, 0x8E, 0x01, 0x00, 0x01,
    0xFF, 0x00, 0x80, 0x00,
};

static bool l0x_perform_single_ref_cal(uint8_t vhv_init_byte)
{
    if (wr_reg8(0x00U, (uint8_t)(0x01U | vhv_init_byte)) != ESP_OK) {
        return false;
    }
    for (int i = 0; i < 100; i++) {
        uint8_t irq = 0U;
        if (rd_reg8(0x13U, &irq) == ESP_OK && (irq & 0x07U) != 0U) {
            (void)wr_reg8(0x0BU, 0x01U);
            (void)wr_reg8(0x00U, 0x00U);
            return true;
        }
        esp_rom_delay_us(2000U);
    }
    return false;
}

static bool l0x_init(void)
{
    /* Set standard I2C mode & capture stop_variable. */
    if (wr_reg8(0x88U, 0x00U) != ESP_OK ||
        wr_reg8(0x80U, 0x01U) != ESP_OK ||
        wr_reg8(0xFFU, 0x01U) != ESP_OK ||
        wr_reg8(0x00U, 0x00U) != ESP_OK ||
        rd_reg8(0x91U, &s_l0x_stop_var) != ESP_OK ||
        wr_reg8(0x00U, 0x01U) != ESP_OK ||
        wr_reg8(0xFFU, 0x00U) != ESP_OK ||
        wr_reg8(0x80U, 0x00U) != ESP_OK) {
        return false;
    }

    uint8_t msrc_cfg = 0U;
    if (rd_reg8(0x60U, &msrc_cfg) != ESP_OK ||
        wr_reg8(0x60U, (uint8_t)(msrc_cfg | 0x12U)) != ESP_OK ||
        wr_reg8_16(0x44U, 0x0020U) != ESP_OK ||
        wr_reg8(0x01U, 0xFFU) != ESP_OK) {
        return false;
    }

    for (size_t i = 0U; i < sizeof(s_l0x_tuning); i += 2U) {
        if (wr_reg8(s_l0x_tuning[i], s_l0x_tuning[i + 1U]) != ESP_OK) {
            return false;
        }
    }

    /* Interrupt on new sample ready (active-low). */
    uint8_t gpio_mux = 0U;
    if (wr_reg8(0x0AU, 0x04U) != ESP_OK ||
        rd_reg8(0x84U, &gpio_mux) != ESP_OK ||
        wr_reg8(0x84U, (uint8_t)(gpio_mux & ~0x10U)) != ESP_OK ||
        wr_reg8(0x0BU, 0x01U) != ESP_OK) {
        return false;
    }

    if (wr_reg8(0x01U, 0xE8U) != ESP_OK) {
        return false;
    }

    /* VHV & Phase calibration */
    if (wr_reg8(0x01U, 0x01U) != ESP_OK || !l0x_perform_single_ref_cal(0x40U)) {
        return false;
    }
    if (wr_reg8(0x01U, 0x02U) != ESP_OK || !l0x_perform_single_ref_cal(0x00U)) {
        return false;
    }
    if (wr_reg8(0x01U, 0xE8U) != ESP_OK) {
        return false;
    }

    /* Start continuous back-to-back ranging. */
    if (wr_reg8(0x80U, 0x01U) != ESP_OK ||
        wr_reg8(0xFFU, 0x01U) != ESP_OK ||
        wr_reg8(0x00U, 0x00U) != ESP_OK ||
        wr_reg8(0x91U, s_l0x_stop_var) != ESP_OK ||
        wr_reg8(0x00U, 0x01U) != ESP_OK ||
        wr_reg8(0xFFU, 0x00U) != ESP_OK ||
        wr_reg8(0x80U, 0x00U) != ESP_OK ||
        wr_reg8(0x00U, 0x02U) != ESP_OK) {
        return false;
    }

    return true;
}

static bool l0x_read_cm(uint16_t *out_cm)
{
    uint8_t irq = 0U;
    if (rd_reg8(0x13U, &irq) != ESP_OK || (irq & 0x07U) == 0U) {
        return false;
    }

    uint8_t buf[12] = {0};
    esp_err_t err = rd_reg8_multi(0x14U, buf, sizeof(buf));
    (void)wr_reg8(0x0BU, 0x01U); /* Clear interrupt */
    if (err != ESP_OK) {
        return false;
    }

    uint8_t range_status = (uint8_t)((buf[0] & 0x78U) >> 3);
    uint16_t range_mm = (uint16_t)(((uint16_t)buf[10] << 8) | buf[11]);

    /* VL53L0X status 11 = RangeValid; out-of-range maps to max away cm. */
    if (range_status != 11U || range_mm == 0U || range_mm >= 2000U) {
        *out_cm = PROTO_AWAY_CM_MAX;
        return true;
    }

    uint16_t cm = (uint16_t)(range_mm / 10U);
    *out_cm = (cm > PROTO_AWAY_CM_MAX) ? PROTO_AWAY_CM_MAX : cm;
    return true;
}

/* =========================================================================
 * Public API
 * ========================================================================= */
static void scan_i2c_bus(void)
{
    ESP_LOGW(TAG, "Scanning I2C bus (SDA=GPIO%d, SCL=GPIO%d)...",
             APP_GPIO_I2C_SDA, APP_GPIO_I2C_SCL);
    int found = 0;
    for (uint16_t addr = 0x08U; addr <= 0x77U; addr++) {
        if (i2c_master_probe(s_i2c_bus, addr, 15) == ESP_OK) {
            ESP_LOGI(TAG, "  I2C device found at 0x%02X", (unsigned)addr);
            found++;
        }
    }
    if (found == 0) {
        ESP_LOGW(TAG, "  No I2C devices responded. Check VIN=3.3V, GND, SDA=GPIO%d, SCL=GPIO%d.",
                 APP_GPIO_I2C_SDA, APP_GPIO_I2C_SCL);
    }
}

bool sensor_vl53_init(void)
{
    s_model = VL53_MODEL_NONE;

#if defined(CONFIG_POMODORO_SENSOR_MOCK)
    ESP_LOGI(TAG, "Sensor configured as MOCK; hardware I2C skipped.");
    return false;
#endif

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = -1,
        .sda_io_num = APP_GPIO_I2C_SDA,
        .scl_io_num = APP_GPIO_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority = 0,
        .trans_queue_depth = 0,
        .flags = {
            .enable_internal_pullup = 1,
            .allow_pd = 0,
        },
    };

    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_i2c_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_new_master_bus failed: %s", esp_err_to_name(err));
        return false;
    }

    if (i2c_master_probe(s_i2c_bus, VL53_I2C_ADDR, 50) != ESP_OK) {
        ESP_LOGW(TAG, "VL53 not detected at 0x%02X", VL53_I2C_ADDR);
        scan_i2c_bus();
        return false;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = VL53_I2C_ADDR,
        .scl_speed_hz = VL53_I2C_FREQ_HZ,
        .scl_wait_us = 0,
        .flags = {
            .disable_ack_check = 0,
        },
    };
    err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_vl53_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "i2c_master_bus_add_device failed: %s", esp_err_to_name(err));
        return false;
    }

    /* Auto-detect VL53L1X (16-bit reg 0x010F == 0xEA, 0xCC) vs VL53L0X (8-bit reg 0xC0 == 0xEE) */
    uint8_t l1x_id[2] = {0};
    if (rd_reg16(0x010FU, l1x_id, 2U) == ESP_OK &&
        l1x_id[0] == 0xEAU && l1x_id[1] == 0xCCU) {
        ESP_LOGI(TAG, "Detected VL53L1X (ID=0x%02X%02X)", l1x_id[0], l1x_id[1]);
        if (l1x_init()) {
            s_model = VL53_MODEL_L1X;
            ESP_LOGI(TAG, "VL53L1X continuous ranging started");
            return true;
        }
        ESP_LOGE(TAG, "VL53L1X initialization failed");
        return false;
    }

    uint8_t l0x_id = 0U;
    if (rd_reg8(0xC0U, &l0x_id) == ESP_OK && l0x_id == 0xEEU) {
        ESP_LOGI(TAG, "Detected VL53L0X (ID=0x%02X)", l0x_id);
        if (l0x_init()) {
            s_model = VL53_MODEL_L0X;
            ESP_LOGI(TAG, "VL53L0X continuous ranging started");
            return true;
        }
        ESP_LOGE(TAG, "VL53L0X initialization failed");
        return false;
    }

    ESP_LOGW(TAG, "Unknown device at 0x29 (L1X_ID=%02X%02X, L0X_ID=%02X)",
             l1x_id[0], l1x_id[1], l0x_id);
    return false;
}

vl53_model_t sensor_vl53_get_model(void)
{
    return s_model;
}

const char *sensor_vl53_model_name(void)
{
    switch (s_model) {
    case VL53_MODEL_L0X:
        return "VL53L0X";
    case VL53_MODEL_L1X:
        return "VL53L1X";
    default:
        return "NONE";
    }
}

bool sensor_vl53_read_cm(uint16_t *out_cm)
{
    if (out_cm == NULL || s_vl53_dev == NULL) {
        return false;
    }

    switch (s_model) {
    case VL53_MODEL_L1X:
        return l1x_read_cm(out_cm);
    case VL53_MODEL_L0X:
        return l0x_read_cm(out_cm);
    default:
        return false;
    }
}

i2c_master_bus_handle_t sensor_vl53_get_i2c_bus(void)
{
    return s_i2c_bus;
}
