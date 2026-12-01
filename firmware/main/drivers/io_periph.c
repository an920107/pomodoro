#include "io_periph.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_attr.h"
#include "esp_err.h"
#include "esp_log.h"

#include "app_config.h"
#include "k_ringbuf.h"

static const char *TAG = "io_periph";

#define BTN_DEBOUNCE_MS     40U
#define BTN_LONG_PRESS_MS   2000U
#define LED_BLINK_HALF_MS   500U

#define BUZZER_LEDC_MODE    LEDC_LOW_SPEED_MODE
#define BUZZER_LEDC_TIMER   LEDC_TIMER_0
#define BUZZER_LEDC_CHANNEL LEDC_CHANNEL_0
#define BUZZER_LEDC_DUTY_ON 512U

typedef struct {
    uint16_t freq_hz;
    uint16_t duration_ms;
} tone_step_t;

static const tone_step_t s_seq_start[] = {
    {2000U, 120U},
};

static const tone_step_t s_seq_end[] = {
    {2400U, 300U},
    {0U,    150U},
    {2400U, 300U},
};

static const tone_step_t s_seq_ack[] = {
    {2600U, 60U},
};

static k_task_id_t s_io_task_id = K_TASK_INVALID;

/* LED state */
static io_led_mode_t s_led_mode = IO_LED_OFF;
static bool s_led_level = false;
static uint32_t s_led_last_toggle_ms = 0U;

/* Button state */
static bool s_btn_stable_pressed = false;
static bool s_btn_last_raw = false;
static bool s_btn_long_fired = false;
static uint32_t s_btn_raw_since_ms = 0U;
static uint32_t s_btn_press_start_ms = 0U;

/* Buzzer sequencer state */
static const tone_step_t *s_tone_steps = NULL;
static uint8_t s_tone_count = 0U;
static uint8_t s_tone_idx = 0U;
static bool s_tone_active = false;
static uint32_t s_tone_step_start_ms = 0U;

static bool read_button_pressed(void)
{
    int level = gpio_get_level(APP_GPIO_BUTTON);
    return APP_BUTTON_ACTIVE_LOW ? (level == 0) : (level != 0);
}

static void IRAM_ATTR button_isr_handler(void *arg)
{
    (void)arg;
    if (s_io_task_id != K_TASK_INVALID) {
        k_sched_signal_task_isr(s_io_task_id);
    }
}

static void buzzer_apply_freq(uint16_t freq_hz)
{
#if APP_BUZZER_PASSIVE
    if (freq_hz == 0U) {
        (void)ledc_set_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL, 0U);
        (void)ledc_update_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL);
    } else {
        (void)ledc_set_freq(BUZZER_LEDC_MODE, BUZZER_LEDC_TIMER, freq_hz);
        (void)ledc_set_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL, BUZZER_LEDC_DUTY_ON);
        (void)ledc_update_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL);
    }
#else
    (void)gpio_set_level(APP_GPIO_BUZZER, (freq_hz > 0U) ? 1 : 0);
#endif
}

static const char *tone_name(io_tone_t tone)
{
    switch (tone) {
    case IO_TONE_START:
        return "START";
    case IO_TONE_END:
        return "END";
    case IO_TONE_ACK:
        return "ACK";
    default:
        return "NONE";
    }
}

void io_periph_init(k_task_id_t io_task_id)
{
    s_io_task_id = io_task_id;

    /* 1. Status LED */
    gpio_config_t led_cfg = {
        .pin_bit_mask = (1ULL << APP_GPIO_LED),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&led_cfg));
    gpio_set_level(APP_GPIO_LED, 0);
    s_led_mode = IO_LED_OFF;
    s_led_level = false;

    /* 2. Buzzer */
#if APP_BUZZER_PASSIVE
    ledc_timer_config_t timer_cfg = {
        .speed_mode = BUZZER_LEDC_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = BUZZER_LEDC_TIMER,
        .freq_hz = 2000U,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer_cfg));

    ledc_channel_config_t ch_cfg = {
        .gpio_num = APP_GPIO_BUZZER,
        .speed_mode = BUZZER_LEDC_MODE,
        .channel = BUZZER_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = BUZZER_LEDC_TIMER,
        .duty = 0U,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ch_cfg));
#else
    gpio_config_t buz_cfg = {
        .pin_bit_mask = (1ULL << APP_GPIO_BUZZER),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&buz_cfg));
    gpio_set_level(APP_GPIO_BUZZER, 0);
#endif
    s_tone_active = false;

    /* 3. Debounced User Button (GPIO edge ISR -> Mini-Kernel signal) */
    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << APP_GPIO_BUTTON),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = APP_BUTTON_ACTIVE_LOW ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
        .pull_down_en = APP_BUTTON_ACTIVE_LOW ? GPIO_PULLDOWN_DISABLE : GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_ANYEDGE,
    };
    ESP_ERROR_CHECK(gpio_config(&btn_cfg));

    esp_err_t isr_err = gpio_install_isr_service(0);
    if (isr_err != ESP_OK && isr_err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(isr_err);
    }
    ESP_ERROR_CHECK(gpio_isr_handler_add(APP_GPIO_BUTTON, button_isr_handler, NULL));

    bool initial_pressed = read_button_pressed();
    s_btn_stable_pressed = initial_pressed;
    s_btn_last_raw = initial_pressed;
    s_btn_long_fired = false;
    s_btn_raw_since_ms = k_sched_now_ms();
    s_btn_press_start_ms = s_btn_raw_since_ms;

    ESP_LOGI(TAG, "IO initialized: LED=GPIO%d BUZ=GPIO%d(%s) BTN=GPIO%d(active_low=%d)",
             APP_GPIO_LED, APP_GPIO_BUZZER,
             APP_BUZZER_PASSIVE ? "PWM" : "ACTIVE",
             APP_GPIO_BUTTON, APP_BUTTON_ACTIVE_LOW);
}

void io_periph_set_led_mode(io_led_mode_t mode)
{
    if (s_led_mode == mode) {
        return;
    }

    s_led_mode = mode;
    switch (mode) {
    case IO_LED_OFF:
        s_led_level = false;
        gpio_set_level(APP_GPIO_LED, 0);
        break;
    case IO_LED_SOLID:
        s_led_level = true;
        gpio_set_level(APP_GPIO_LED, 1);
        break;
    case IO_LED_BLINK_SLOW:
        s_led_level = true;
        s_led_last_toggle_ms = k_sched_now_ms();
        gpio_set_level(APP_GPIO_LED, 1);
        break;
    }
    ESP_LOGI(TAG, "LED mode -> %d", (int)mode);
}

void io_periph_play_tone(io_tone_t tone)
{
    const tone_step_t *steps = NULL;
    uint8_t count = 0U;

    switch (tone) {
    case IO_TONE_START:
        steps = s_seq_start;
        count = (uint8_t)(sizeof(s_seq_start) / sizeof(s_seq_start[0]));
        break;
    case IO_TONE_END:
        steps = s_seq_end;
        count = (uint8_t)(sizeof(s_seq_end) / sizeof(s_seq_end[0]));
        break;
    case IO_TONE_ACK:
        steps = s_seq_ack;
        count = (uint8_t)(sizeof(s_seq_ack) / sizeof(s_seq_ack[0]));
        break;
    default:
        io_periph_stop_tone();
        return;
    }

    s_tone_steps = steps;
    s_tone_count = count;
    s_tone_idx = 0U;
    s_tone_active = true;
    s_tone_step_start_ms = k_sched_now_ms();
    buzzer_apply_freq(steps[0].freq_hz);

    ESP_LOGI(TAG, "[BUZZER] play tone=%s", tone_name(tone));
}

void io_periph_stop_tone(void)
{
    if (s_tone_active) {
        s_tone_active = false;
        s_tone_steps = NULL;
        s_tone_count = 0U;
        s_tone_idx = 0U;
    }
    buzzer_apply_freq(0U);
}

void io_periph_tick_20ms(void)
{
    uint32_t now = k_sched_now_ms();

    /* 1. Debounced button state machine */
    bool raw_pressed = read_button_pressed();
    if (raw_pressed != s_btn_last_raw) {
        s_btn_last_raw = raw_pressed;
        s_btn_raw_since_ms = now;
    } else if ((raw_pressed != s_btn_stable_pressed) &&
               ((now - s_btn_raw_since_ms) >= BTN_DEBOUNCE_MS)) {
        s_btn_stable_pressed = raw_pressed;
        if (s_btn_stable_pressed) {
            s_btn_press_start_ms = now;
            s_btn_long_fired = false;
        } else if (!s_btn_long_fired) {
            k_event_t evt = {
                .type = K_EVT_BTN_SHORT_PRESS,
                .timestamp_ms = now,
            };
            (void)k_sched_post_event(&evt);
        }
    }

    if (s_btn_stable_pressed && !s_btn_long_fired &&
        ((now - s_btn_press_start_ms) >= BTN_LONG_PRESS_MS)) {
        s_btn_long_fired = true;
        k_event_t evt = {
            .type = K_EVT_BTN_LONG_PRESS,
            .timestamp_ms = now,
        };
        (void)k_sched_post_event(&evt);
    }

    /* 2. LED slow blink */
    if (s_led_mode == IO_LED_BLINK_SLOW &&
        ((now - s_led_last_toggle_ms) >= LED_BLINK_HALF_MS)) {
        s_led_last_toggle_ms = now;
        s_led_level = !s_led_level;
        gpio_set_level(APP_GPIO_LED, s_led_level ? 1 : 0);
    }

    /* 3. Non-blocking buzzer tone sequencer */
    if (s_tone_active && s_tone_steps != NULL &&
        ((now - s_tone_step_start_ms) >= s_tone_steps[s_tone_idx].duration_ms)) {
        s_tone_idx++;
        if (s_tone_idx >= s_tone_count) {
            io_periph_stop_tone();
        } else {
            s_tone_step_start_ms = now;
            buzzer_apply_freq(s_tone_steps[s_tone_idx].freq_hz);
        }
    }
}
