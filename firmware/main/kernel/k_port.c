#include "k_port.h"

#include "driver/gptimer.h"
#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "k_port";

static portMUX_TYPE s_crit_mux = portMUX_INITIALIZER_UNLOCKED;
static TaskHandle_t volatile s_sched_task = NULL;
static gptimer_handle_t s_systick_timer = NULL;
static k_systick_isr_cb_t volatile s_systick_cb = NULL;

void k_port_enter_critical(void)
{
    portENTER_CRITICAL(&s_crit_mux);
}

void k_port_exit_critical(void)
{
    portEXIT_CRITICAL(&s_crit_mux);
}

void IRAM_ATTR k_port_enter_critical_isr(void)
{
    portENTER_CRITICAL_ISR(&s_crit_mux);
}

void IRAM_ATTR k_port_exit_critical_isr(void)
{
    portEXIT_CRITICAL_ISR(&s_crit_mux);
}

uint64_t k_port_time_us(void)
{
    int64_t t = esp_timer_get_time();
    return (t > 0) ? (uint64_t)t : 0ULL;
}

void k_port_bind_sched_context(void)
{
    s_sched_task = xTaskGetCurrentTaskHandle();
}

void k_port_wake(void)
{
    TaskHandle_t task = s_sched_task;
    if (task != NULL) {
        xTaskNotifyGive(task);
    }
}

void IRAM_ATTR k_port_wake_from_isr(void)
{
    TaskHandle_t task = s_sched_task;
    if (task != NULL) {
        BaseType_t hpw = pdFALSE;
        vTaskNotifyGiveFromISR(task, &hpw);
        portYIELD_FROM_ISR(hpw);
    }
}

void k_port_cpu_idle(uint32_t max_wait_ms)
{
    if (max_wait_ms == 0U) {
        max_wait_ms = 1U;
    }
    TickType_t ticks = pdMS_TO_TICKS(max_wait_ms);
    if (ticks == 0) {
        ticks = 1;
    }
    (void)ulTaskNotifyTake(pdTRUE, ticks);
}

static bool IRAM_ATTR systick_alarm_cb(gptimer_handle_t timer,
                                       const gptimer_alarm_event_data_t *edata,
                                       void *user_ctx)
{
    (void)timer;
    (void)edata;
    (void)user_ctx;

    k_systick_isr_cb_t cb = s_systick_cb;
    if (cb != NULL) {
        cb();
    }

    TaskHandle_t task = s_sched_task;
    if (task != NULL) {
        BaseType_t hpw = pdFALSE;
        vTaskNotifyGiveFromISR(task, &hpw);
        return (hpw == pdTRUE);
    }
    return false;
}

bool k_port_systick_start(k_systick_isr_cb_t cb)
{
    if (cb == NULL) {
        return false;
    }
    if (s_systick_timer != NULL) {
        return true;
    }

    s_systick_cb = cb;

    gptimer_config_t timer_cfg = {
        .clk_src = GPTIMER_CLK_SRC_DEFAULT,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000U, /* 1 MHz -> 1 tick = 1 us */
        .intr_priority = 0,
        .flags = {
            .intr_shared = 0,
            .allow_pd = 0,
        },
    };

    esp_err_t err = gptimer_new_timer(&timer_cfg, &s_systick_timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_new_timer failed: %s", esp_err_to_name(err));
        s_systick_timer = NULL;
        return false;
    }

    gptimer_event_callbacks_t cbs = {
        .on_alarm = systick_alarm_cb,
    };
    err = gptimer_register_event_callbacks(s_systick_timer, &cbs, NULL);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_register_event_callbacks failed: %s", esp_err_to_name(err));
        (void)gptimer_del_timer(s_systick_timer);
        s_systick_timer = NULL;
        return false;
    }

    gptimer_alarm_config_t alarm_cfg = {
        .alarm_count = 1000ULL, /* 1000 us = 1 ms SysTick */
        .reload_count = 0ULL,
        .flags = {
            .auto_reload_on_alarm = 1,
        },
    };
    err = gptimer_set_alarm_action(s_systick_timer, &alarm_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_set_alarm_action failed: %s", esp_err_to_name(err));
        (void)gptimer_del_timer(s_systick_timer);
        s_systick_timer = NULL;
        return false;
    }

    err = gptimer_enable(s_systick_timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_enable failed: %s", esp_err_to_name(err));
        (void)gptimer_del_timer(s_systick_timer);
        s_systick_timer = NULL;
        return false;
    }

    err = gptimer_start(s_systick_timer);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "gptimer_start failed: %s", esp_err_to_name(err));
        (void)gptimer_disable(s_systick_timer);
        (void)gptimer_del_timer(s_systick_timer);
        s_systick_timer = NULL;
        return false;
    }

    ESP_LOGI(TAG, "Hardware GPTimer SysTick started (1000 Hz / 1 ms)");
    return true;
}

void k_port_systick_stop(void)
{
    if (s_systick_timer == NULL) {
        return;
    }
    (void)gptimer_stop(s_systick_timer);
    (void)gptimer_disable(s_systick_timer);
    (void)gptimer_del_timer(s_systick_timer);
    s_systick_timer = NULL;
    s_systick_cb = NULL;
}
