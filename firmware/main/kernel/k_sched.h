#ifndef K_SCHED_H
#define K_SCHED_H

#include <stdbool.h>
#include <stdint.h>

#include "k_ringbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Priority Cooperative Scheduler + System Event Bus + WCET Profiler
 */

#define K_SCHED_MAX_TASKS 12U
#define K_TASK_INVALID    (-1)

typedef enum {
    K_PRIO_CRITICAL = 0,
    K_PRIO_HIGH     = 1,
    K_PRIO_NORMAL   = 2,
    K_PRIO_LOW      = 3,
} k_prio_t;

typedef void (*k_task_fn_t)(void *arg);
typedef int8_t k_task_id_t;

void k_sched_init(void);
k_task_id_t k_sched_add_task(const char *name,
                             k_task_fn_t fn,
                             void *arg,
                             k_prio_t prio,
                             uint32_t period_ms);

void k_sched_set_event_task(k_task_id_t id);
void k_sched_set_task_enabled(k_task_id_t id, bool enabled);

void k_sched_signal_task(k_task_id_t id);
void k_sched_signal_task_isr(k_task_id_t id);

bool k_sched_post_event(const k_event_t *evt);
bool k_sched_post_event_isr(const k_event_t *evt);
bool k_sched_pop_event(k_event_t *out_evt);

uint32_t k_sched_now_ms(void);
void k_sched_on_systick_isr(void);

bool k_sched_run_once(void);
void k_sched_run(void);

void k_sched_dump_stats(void);

#ifdef __cplusplus
}
#endif

#endif /* K_SCHED_H */
