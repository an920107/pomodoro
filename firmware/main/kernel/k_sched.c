#include "k_sched.h"

#include <inttypes.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "k_port.h"

static const char *TAG = "k_sched";

#define K_SCHED_MAX_IDLE_MS 100U

typedef struct {
    const char *name;
    k_task_fn_t fn;
    void *arg;
    k_prio_t prio;
    uint32_t period_ms;
    uint32_t next_run_ms;
    bool allocated;
    bool enabled;
    bool ready;
    uint32_t run_count;
    uint32_t last_exec_us;
    uint32_t max_exec_us;
    uint64_t total_exec_us;
    uint32_t overrun_count;
} k_tcb_t;

static k_tcb_t s_tasks[K_SCHED_MAX_TASKS];
static uint8_t s_task_count = 0U;
static k_ringbuf_t s_evt_queue;
static k_task_id_t s_evt_task_id = K_TASK_INVALID;
static volatile uint32_t s_systick_ms = 0U;

void k_sched_init(void)
{
    k_port_enter_critical();
    memset(s_tasks, 0, sizeof(s_tasks));
    s_task_count = 0U;
    s_evt_task_id = K_TASK_INVALID;
    s_systick_ms = 0U;
    k_port_exit_critical();

    k_ringbuf_init(&s_evt_queue);
}

k_task_id_t k_sched_add_task(const char *name,
                             k_task_fn_t fn,
                             void *arg,
                             k_prio_t prio,
                             uint32_t period_ms)
{
    if (fn == NULL || name == NULL) {
        return K_TASK_INVALID;
    }

    k_task_id_t id = K_TASK_INVALID;
    k_port_enter_critical();
    if (s_task_count < K_SCHED_MAX_TASKS) {
        id = (k_task_id_t)s_task_count;
        k_tcb_t *tcb = &s_tasks[s_task_count];
        s_task_count++;

        tcb->name = name;
        tcb->fn = fn;
        tcb->arg = arg;
        tcb->prio = prio;
        tcb->period_ms = period_ms;
        tcb->next_run_ms = s_systick_ms + period_ms;
        tcb->allocated = true;
        tcb->enabled = true;
        tcb->ready = false;
    }
    k_port_exit_critical();

    if (id == K_TASK_INVALID) {
        ESP_LOGE(TAG, "Task table full (max=%u), failed to add '%s'",
                 (unsigned)K_SCHED_MAX_TASKS, name);
    }
    return id;
}

void k_sched_set_event_task(k_task_id_t id)
{
    k_port_enter_critical();
    if (id >= 0 && (uint8_t)id < s_task_count) {
        s_evt_task_id = id;
    }
    k_port_exit_critical();
}

void k_sched_set_task_enabled(k_task_id_t id, bool enabled)
{
    if (id < 0) {
        return;
    }
    k_port_enter_critical();
    if ((uint8_t)id < s_task_count) {
        s_tasks[id].enabled = enabled;
        if (enabled && s_tasks[id].period_ms > 0U) {
            s_tasks[id].next_run_ms = s_systick_ms + s_tasks[id].period_ms;
        }
    }
    k_port_exit_critical();
}

void k_sched_signal_task(k_task_id_t id)
{
    if (id < 0) {
        return;
    }
    bool valid = false;
    k_port_enter_critical();
    if ((uint8_t)id < s_task_count && s_tasks[id].allocated) {
        s_tasks[id].ready = true;
        valid = true;
    }
    k_port_exit_critical();

    if (valid) {
        k_port_wake();
    }
}

void IRAM_ATTR k_sched_signal_task_isr(k_task_id_t id)
{
    if (id < 0) {
        return;
    }
    bool valid = false;
    k_port_enter_critical_isr();
    if ((uint8_t)id < s_task_count && s_tasks[id].allocated) {
        s_tasks[id].ready = true;
        valid = true;
    }
    k_port_exit_critical_isr();

    if (valid) {
        k_port_wake_from_isr();
    }
}

bool k_sched_post_event(const k_event_t *evt)
{
    if (evt == NULL) {
        return false;
    }
    k_event_t stamped = *evt;
    if (stamped.timestamp_ms == 0U) {
        stamped.timestamp_ms = k_sched_now_ms();
    }
    if (!k_ringbuf_push(&s_evt_queue, &stamped)) {
        return false;
    }
    if (s_evt_task_id != K_TASK_INVALID) {
        k_sched_signal_task(s_evt_task_id);
    }
    return true;
}

bool IRAM_ATTR k_sched_post_event_isr(const k_event_t *evt)
{
    if (evt == NULL) {
        return false;
    }
    k_event_t stamped = *evt;
    if (stamped.timestamp_ms == 0U) {
        stamped.timestamp_ms = s_systick_ms;
    }
    if (!k_ringbuf_push_isr(&s_evt_queue, &stamped)) {
        return false;
    }
    if (s_evt_task_id != K_TASK_INVALID) {
        k_sched_signal_task_isr(s_evt_task_id);
    }
    return true;
}

bool k_sched_pop_event(k_event_t *out_evt)
{
    return k_ringbuf_pop(&s_evt_queue, out_evt);
}

uint32_t k_sched_now_ms(void)
{
    return s_systick_ms;
}

void IRAM_ATTR k_sched_on_systick_isr(void)
{
    s_systick_ms++;
}

static int8_t select_next_runnable_task(uint32_t now_ms, uint32_t *out_sleep_ms)
{
    int8_t best_idx = -1;
    k_prio_t best_prio = (k_prio_t)(K_PRIO_LOW + 1);
    uint32_t min_wait_ms = K_SCHED_MAX_IDLE_MS;

    k_port_enter_critical();
    for (uint8_t i = 0U; i < s_task_count; i++) {
        k_tcb_t *tcb = &s_tasks[i];
        if (!tcb->allocated || !tcb->enabled) {
            continue;
        }

        bool is_due = false;
        if (tcb->ready) {
            is_due = true;
        } else if (tcb->period_ms > 0U) {
            int32_t diff = (int32_t)(tcb->next_run_ms - now_ms);
            if (diff <= 0) {
                is_due = true;
            } else if ((uint32_t)diff < min_wait_ms) {
                min_wait_ms = (uint32_t)diff;
            }
        }

        if (is_due && (tcb->prio < best_prio)) {
            best_prio = tcb->prio;
            best_idx = (int8_t)i;
        }
    }

    if (best_idx >= 0) {
        k_tcb_t *chosen = &s_tasks[best_idx];
        chosen->ready = false;
        if (chosen->period_ms > 0U) {
            int32_t lag = (int32_t)(now_ms - chosen->next_run_ms);
            if (lag >= 0) {
                chosen->next_run_ms += chosen->period_ms;
                if ((int32_t)(now_ms - chosen->next_run_ms) >= 0) {
                    chosen->overrun_count++;
                    chosen->next_run_ms = now_ms + chosen->period_ms;
                }
            } else {
                chosen->next_run_ms = now_ms + chosen->period_ms;
            }
        }
    }
    k_port_exit_critical();

    if (out_sleep_ms != NULL) {
        *out_sleep_ms = (best_idx >= 0) ? 0U : min_wait_ms;
    }
    return best_idx;
}

bool k_sched_run_once(void)
{
    uint32_t now_ms = k_sched_now_ms();
    int8_t idx = select_next_runnable_task(now_ms, NULL);
    if (idx < 0) {
        return false;
    }

    k_task_fn_t fn = s_tasks[idx].fn;
    void *arg = s_tasks[idx].arg;

    uint64_t t0 = k_port_time_us();
    fn(arg);
    uint64_t t1 = k_port_time_us();

    uint32_t elapsed_us = (t1 >= t0) ? (uint32_t)(t1 - t0) : 0U;

    k_port_enter_critical();
    k_tcb_t *tcb = &s_tasks[idx];
    tcb->run_count++;
    tcb->last_exec_us = elapsed_us;
    tcb->total_exec_us += elapsed_us;
    if (elapsed_us > tcb->max_exec_us) {
        tcb->max_exec_us = elapsed_us;
    }
    k_port_exit_critical();

    return true;
}

void k_sched_run(void)
{
    k_port_bind_sched_context();
    if (!k_port_systick_start(k_sched_on_systick_isr)) {
        ESP_LOGE(TAG, "Failed to start hardware SysTick!");
        return;
    }

    ESP_LOGI(TAG, "Mini-Kernel scheduler loop started (%u tasks registered)",
             (unsigned)s_task_count);

    for (;;) {
        uint32_t sleep_ms = 0U;
        uint32_t now_ms = k_sched_now_ms();
        int8_t idx = select_next_runnable_task(now_ms, &sleep_ms);

        if (idx >= 0) {
            k_task_fn_t fn = s_tasks[idx].fn;
            void *arg = s_tasks[idx].arg;

            uint64_t t0 = k_port_time_us();
            fn(arg);
            uint64_t t1 = k_port_time_us();
            uint32_t elapsed_us = (t1 >= t0) ? (uint32_t)(t1 - t0) : 0U;

            k_port_enter_critical();
            k_tcb_t *tcb = &s_tasks[idx];
            tcb->run_count++;
            tcb->last_exec_us = elapsed_us;
            tcb->total_exec_us += elapsed_us;
            if (elapsed_us > tcb->max_exec_us) {
                tcb->max_exec_us = elapsed_us;
            }
            k_port_exit_critical();
        } else {
            k_port_cpu_idle(sleep_ms);
        }
    }
}

void k_sched_dump_stats(void)
{
    k_ringbuf_stats_t evt_st;
    k_ringbuf_get_stats(&s_evt_queue, &evt_st);
    uint32_t now_ms = k_sched_now_ms();

    ESP_LOGI(TAG, "=== k_sched Profile (tick=%" PRIu32 " ms | evt q=%u/%u peak=%u ovf=%" PRIu32 ") ===",
             now_ms, evt_st.count, evt_st.capacity, evt_st.peak_count, evt_st.overflow_count);
    ESP_LOGI(TAG, "  %-14s %4s %6s %8s %7s %7s %7s %4s",
             "TASK", "PRIO", "PERIOD", "RUNS", "LASTus", "WCETus", "AVGus", "OVR");

    for (uint8_t i = 0U; i < s_task_count; i++) {
        k_tcb_t snap;
        k_port_enter_critical();
        snap = s_tasks[i];
        k_port_exit_critical();

        uint32_t avg_us = (snap.run_count > 0U)
                              ? (uint32_t)(snap.total_exec_us / snap.run_count)
                              : 0U;
        ESP_LOGI(TAG, "  %-14s %4u %6" PRIu32 " %8" PRIu32 " %7" PRIu32 " %7" PRIu32 " %7" PRIu32 " %4" PRIu32,
                 snap.name, (unsigned)snap.prio, snap.period_ms, snap.run_count,
                 snap.last_exec_us, snap.max_exec_us, avg_us, snap.overrun_count);
    }
}
