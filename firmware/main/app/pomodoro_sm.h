#ifndef POMODORO_SM_H
#define POMODORO_SM_H

#include <stdbool.h>
#include <stdint.h>

#include "k_sched.h"
#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Pomodoro 6-State Machine (Single Source of Truth)
 * Runs cooperatively inside Mini-Kernel tasks.
 */

typedef enum {
    POMODORO_TONE_START = 0,
    POMODORO_TONE_END = 1,
} pomodoro_tone_t;

typedef void (*pomodoro_state_cb_t)(pomodoro_state_t state);
typedef void (*pomodoro_tone_cb_t)(pomodoro_tone_t tone);

void pomodoro_sm_init(k_task_id_t timer_task_id);
void pomodoro_sm_set_io_callbacks(pomodoro_state_cb_t state_cb,
                                  pomodoro_tone_cb_t tone_cb);

void pomodoro_sm_get_status(pomodoro_status_t *out);
void pomodoro_sm_get_config(pomodoro_config_t *out);
void pomodoro_sm_set_config(const pomodoro_config_t *cfg);

proto_err_t pomodoro_sm_start_focus(int32_t todo_id);
proto_err_t pomodoro_sm_start_break(void);
proto_err_t pomodoro_sm_pause(void);
proto_err_t pomodoro_sm_resume(void);
proto_err_t pomodoro_sm_stop(void);

void pomodoro_sm_on_tick_1s(void);
void pomodoro_sm_on_away_changed(bool away);
void pomodoro_sm_on_history_changed(void);
void pomodoro_sm_refresh_status(bool notify);
bool pomodoro_sm_toggle_mute(void);

bool pomodoro_sm_selftest(void);

#ifdef __cplusplus
}
#endif

#endif /* POMODORO_SM_H */
