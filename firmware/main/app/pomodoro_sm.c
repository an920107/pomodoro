#include "pomodoro_sm.h"

#include <inttypes.h>

#include "esp_log.h"

#include "history_queue.h"
#include "proto_handler.h"

static const char *TAG = "pomodoro_sm";

static pomodoro_config_t s_config = {
    .focus_min = PROTO_FOCUS_MIN_DEFAULT,
    .break_min = PROTO_BREAK_MIN_DEFAULT,
    .mute = false,
    .away_cm = PROTO_AWAY_CM_DEFAULT,
    .away_grace = PROTO_AWAY_GRACE_DEFAULT,
};

static pomodoro_state_t s_state = POMODORO_STATE_IDLE;
static uint32_t s_remaining_sec = 0U;
static uint32_t s_total_sec = 0U;
static bool s_away = false;
static int32_t s_active_todo_id = PROTO_UNBOUND_TODO_ID;
static int64_t s_active_start_epoch = 0;
static k_task_id_t s_timer_task_id = K_TASK_INVALID;
static pomodoro_state_cb_t s_state_cb = NULL;
static pomodoro_tone_cb_t s_tone_cb = NULL;

static void notify_state_cb(void)
{
    if (s_state_cb != NULL) {
        s_state_cb(s_state);
    }
}

static void notify_tone_cb(pomodoro_tone_t tone)
{
    if (s_tone_cb != NULL) {
        s_tone_cb(tone);
    }
}

static void publish_current_status(bool notify)
{
    pomodoro_status_t st;
    pomodoro_sm_get_status(&st);
    proto_publish_status(&st, notify);
}

static void reset_to_idle(void)
{
    k_sched_set_task_enabled(s_timer_task_id, false);
    s_state = POMODORO_STATE_IDLE;
    s_remaining_sec = 0U;
    s_total_sec = 0U;
    s_active_todo_id = PROTO_UNBOUND_TODO_ID;
    s_active_start_epoch = 0;
}

static void set_default_config(void)
{
    s_config = (pomodoro_config_t){
        .focus_min = PROTO_FOCUS_MIN_DEFAULT,
        .break_min = PROTO_BREAK_MIN_DEFAULT,
        .mute = false,
        .away_cm = PROTO_AWAY_CM_DEFAULT,
        .away_grace = PROTO_AWAY_GRACE_DEFAULT,
    };
}

void pomodoro_sm_init(k_task_id_t timer_task_id)
{
    s_timer_task_id = timer_task_id;
    set_default_config();
    s_away = false;
    reset_to_idle();
    publish_current_status(false);
    notify_state_cb();
}

void pomodoro_sm_set_io_callbacks(pomodoro_state_cb_t state_cb,
                                  pomodoro_tone_cb_t tone_cb)
{
    s_state_cb = state_cb;
    s_tone_cb = tone_cb;
    notify_state_cb();
}

void pomodoro_sm_get_status(pomodoro_status_t *out)
{
    if (out == NULL) {
        return;
    }
    *out = (pomodoro_status_t){
        .state = s_state,
        .remaining_sec = s_remaining_sec,
        .total_sec = s_total_sec,
        .away = s_away,
        .todo_id = s_active_todo_id,
        .unsynced_count = history_queue_count(),
    };
}

void pomodoro_sm_get_config(pomodoro_config_t *out)
{
    if (out != NULL) {
        *out = s_config;
    }
}

void pomodoro_sm_set_config(const pomodoro_config_t *cfg)
{
    if (cfg != NULL) {
        s_config = *cfg;
    }
}

proto_err_t pomodoro_sm_start_focus(int32_t todo_id)
{
    if (s_state != POMODORO_STATE_IDLE) {
        return ERR_INVALID_STATE;
    }
    if (todo_id < PROTO_UNBOUND_TODO_ID) {
        return ERR_INVALID_PARAM;
    }

    s_state = POMODORO_STATE_FOCUS_RUNNING;
    s_total_sec = (uint32_t)s_config.focus_min * 60U;
    s_remaining_sec = s_total_sec;
    s_active_todo_id = todo_id;
    s_active_start_epoch = proto_get_unix_epoch();

    k_sched_set_task_enabled(s_timer_task_id, true);

    if (!s_config.mute) {
        ESP_LOGI(TAG, "[TONE] START_FOCUS");
        notify_tone_cb(POMODORO_TONE_START);
    }
    ESP_LOGI(TAG, "Focus started: dur=%" PRIu32 "s todo_id=%" PRId32,
             s_total_sec, s_active_todo_id);

    notify_state_cb();
    publish_current_status(true);
    return ERR_OK;
}

proto_err_t pomodoro_sm_start_break(void)
{
    if (s_state != POMODORO_STATE_IDLE) {
        return ERR_INVALID_STATE;
    }

    s_state = POMODORO_STATE_BREAK_RUNNING;
    s_total_sec = (uint32_t)s_config.break_min * 60U;
    s_remaining_sec = s_total_sec;
    s_active_todo_id = PROTO_UNBOUND_TODO_ID;
    s_active_start_epoch = proto_get_unix_epoch();

    k_sched_set_task_enabled(s_timer_task_id, true);

    ESP_LOGI(TAG, "Break started: dur=%" PRIu32 "s", s_total_sec);
    notify_state_cb();
    publish_current_status(true);
    return ERR_OK;
}

proto_err_t pomodoro_sm_pause(void)
{
    if (s_state == POMODORO_STATE_FOCUS_RUNNING) {
        s_state = POMODORO_STATE_FOCUS_PAUSED_USER;
    } else if (s_state == POMODORO_STATE_BREAK_RUNNING) {
        s_state = POMODORO_STATE_BREAK_PAUSED_USER;
    } else {
        return ERR_INVALID_STATE;
    }

    k_sched_set_task_enabled(s_timer_task_id, false);
    ESP_LOGI(TAG, "Paused by user -> state=%d (rem=%" PRIu32 "s)",
             (int)s_state, s_remaining_sec);
    notify_state_cb();
    publish_current_status(true);
    return ERR_OK;
}

proto_err_t pomodoro_sm_resume(void)
{
    if (s_state == POMODORO_STATE_FOCUS_PAUSED_USER) {
        s_state = POMODORO_STATE_FOCUS_RUNNING;
    } else if (s_state == POMODORO_STATE_BREAK_PAUSED_USER) {
        s_state = POMODORO_STATE_BREAK_RUNNING;
    } else {
        return ERR_INVALID_STATE;
    }

    k_sched_set_task_enabled(s_timer_task_id, true);
    ESP_LOGI(TAG, "Resumed -> state=%d (rem=%" PRIu32 "s)",
             (int)s_state, s_remaining_sec);
    notify_state_cb();
    publish_current_status(true);
    return ERR_OK;
}

proto_err_t pomodoro_sm_stop(void)
{
    bool was_focus = (s_state == POMODORO_STATE_FOCUS_RUNNING ||
                      s_state == POMODORO_STATE_FOCUS_PAUSED_USER ||
                      s_state == POMODORO_STATE_FOCUS_PAUSED_AWAY);
    uint32_t elapsed = (s_total_sec >= s_remaining_sec)
                           ? (s_total_sec - s_remaining_sec)
                           : 0U;
    int32_t aborted_todo_id = s_active_todo_id;
    int64_t start_epoch = s_active_start_epoch;

    reset_to_idle();

    if (was_focus && elapsed >= PROTO_MIN_ABORT_LOG_SEC) {
        (void)history_queue_push(start_epoch,
                                 elapsed,
                                 SESSION_TYPE_FOCUS,
                                 SESSION_RESULT_ABORTED,
                                 aborted_todo_id);
    }

    ESP_LOGI(TAG, "Stopped -> IDLE (elapsed=%" PRIu32 "s)", elapsed);
    notify_state_cb();
    publish_current_status(true);
    return ERR_OK;
}

void pomodoro_sm_on_tick_1s(void)
{
    if (s_state != POMODORO_STATE_FOCUS_RUNNING &&
        s_state != POMODORO_STATE_BREAK_RUNNING) {
        k_sched_set_task_enabled(s_timer_task_id, false);
        return;
    }

    if (s_remaining_sec > 1U) {
        s_remaining_sec--;
        publish_current_status(true);
        return;
    }

    bool was_focus = (s_state == POMODORO_STATE_FOCUS_RUNNING);
    session_type_t type = was_focus ? SESSION_TYPE_FOCUS : SESSION_TYPE_BREAK;
    uint32_t completed_dur = s_total_sec;
    int32_t completed_todo_id = was_focus ? s_active_todo_id : PROTO_UNBOUND_TODO_ID;
    int64_t start_epoch = s_active_start_epoch;

    reset_to_idle();

    (void)history_queue_push(start_epoch,
                             completed_dur,
                             type,
                             SESSION_RESULT_COMPLETED,
                             completed_todo_id);

    if (!s_config.mute) {
        ESP_LOGI(TAG, "[TONE] SESSION_END (%s)", was_focus ? "FOCUS" : "BREAK");
        notify_tone_cb(POMODORO_TONE_END);
    }
    ESP_LOGI(TAG, "Session completed (%s, dur=%" PRIu32 "s)",
             was_focus ? "FOCUS" : "BREAK", completed_dur);
    notify_state_cb();
    publish_current_status(true);
}

void pomodoro_sm_on_away_changed(bool away)
{
    s_away = away;
    if (away && s_state == POMODORO_STATE_FOCUS_RUNNING) {
        s_state = POMODORO_STATE_FOCUS_PAUSED_AWAY;
        k_sched_set_task_enabled(s_timer_task_id, false);
        ESP_LOGI(TAG, "User away -> FOCUS_PAUSED_AWAY (rem=%" PRIu32 "s)", s_remaining_sec);
        notify_state_cb();
    } else if (!away && s_state == POMODORO_STATE_FOCUS_PAUSED_AWAY) {
        s_state = POMODORO_STATE_FOCUS_RUNNING;
        k_sched_set_task_enabled(s_timer_task_id, true);
        ESP_LOGI(TAG, "User returned -> FOCUS_RUNNING (rem=%" PRIu32 "s)", s_remaining_sec);
        notify_state_cb();
    }
    publish_current_status(true);
}

void pomodoro_sm_on_history_changed(void)
{
    publish_current_status(true);
}

void pomodoro_sm_refresh_status(bool notify)
{
    notify_state_cb();
    publish_current_status(notify);
}

bool pomodoro_sm_toggle_mute(void)
{
    s_config.mute = !s_config.mute;
    ESP_LOGI(TAG, "Mute toggled -> %s", s_config.mute ? "true" : "false");
    return s_config.mute;
}

bool pomodoro_sm_selftest(void)
{
    ESP_LOGI(TAG, "Running Pomodoro SM & History FIFO self-test...");
    k_task_id_t saved_timer = s_timer_task_id;
    pomodoro_state_cb_t saved_state_cb = s_state_cb;
    pomodoro_tone_cb_t saved_tone_cb = s_tone_cb;
    s_state_cb = NULL;
    s_tone_cb = NULL;
    bool ok = true;

    history_queue_init();
    pomodoro_sm_init(saved_timer);

    /* 1. State transitions & away guard */
    pomodoro_config_t test_cfg = s_config;
    test_cfg.focus_min = 1U;
    test_cfg.break_min = 1U;
    test_cfg.mute = true;
    pomodoro_sm_set_config(&test_cfg);

    if (pomodoro_sm_start_focus(12) != ERR_OK ||
        s_state != POMODORO_STATE_FOCUS_RUNNING ||
        pomodoro_sm_pause() != ERR_OK ||
        s_state != POMODORO_STATE_FOCUS_PAUSED_USER ||
        pomodoro_sm_pause() != ERR_INVALID_STATE ||
        pomodoro_sm_resume() != ERR_OK ||
        s_state != POMODORO_STATE_FOCUS_RUNNING) {
        ESP_LOGE(TAG, "[FAIL] test_pomodoro_sm: focus start/pause/resume failed");
        ok = false;
    }

    pomodoro_sm_on_away_changed(true);
    if (s_state != POMODORO_STATE_FOCUS_PAUSED_AWAY ||
        pomodoro_sm_resume() != ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "[FAIL] test_pomodoro_sm: away pause or invalid manual resume failed");
        ok = false;
    }
    pomodoro_sm_on_away_changed(false);
    if (s_state != POMODORO_STATE_FOCUS_RUNNING) {
        ESP_LOGE(TAG, "[FAIL] test_pomodoro_sm: away auto-resume failed");
        ok = false;
    }

    /* 2. Countdown to completion & history peek/ack */
    for (int i = 0; i < 60; i++) {
        pomodoro_sm_on_tick_1s();
    }
    if (s_state != POMODORO_STATE_IDLE || history_queue_count() != 1U) {
        ESP_LOGE(TAG, "[FAIL] test_pomodoro_sm: session did not complete cleanly");
        ok = false;
    }

    pomodoro_session_log_t log = {0};
    uint16_t rem = 99U;
    if (history_queue_peek(&log) != ERR_OK ||
        log.duration_sec != 60U ||
        log.type != SESSION_TYPE_FOCUS ||
        log.result != SESSION_RESULT_COMPLETED ||
        log.todo_id != 12 ||
        history_queue_ack(log.log_id + 1U, &rem) != ERR_HIST_ID_MISMATCH ||
        history_queue_ack(log.log_id, &rem) != ERR_OK ||
        rem != 0U ||
        history_queue_peek(&log) != ERR_HIST_EMPTY) {
        ESP_LOGE(TAG, "[FAIL] test_pomodoro_sm: history peek/ack failed");
        ok = false;
    }

    /* 3. Abort logging >= 60s vs < 60s */
    test_cfg.focus_min = 2U;
    pomodoro_sm_set_config(&test_cfg);
    (void)pomodoro_sm_start_focus(-1);
    for (int i = 0; i < 60; i++) {
        pomodoro_sm_on_tick_1s();
    }
    (void)pomodoro_sm_stop();
    if (history_queue_count() != 1U ||
        history_queue_peek(&log) != ERR_OK ||
        log.result != SESSION_RESULT_ABORTED ||
        log.duration_sec != 60U) {
        ESP_LOGE(TAG, "[FAIL] test_pomodoro_sm: abort >= 60s did not log correctly");
        ok = false;
    }
    (void)history_queue_ack(log.log_id, &rem);

    (void)pomodoro_sm_start_focus(-1);
    for (int i = 0; i < 30; i++) {
        pomodoro_sm_on_tick_1s();
    }
    (void)pomodoro_sm_stop();
    if (history_queue_count() != 0U) {
        ESP_LOGE(TAG, "[FAIL] test_pomodoro_sm: abort < 60s unexpectedly logged");
        ok = false;
    }

    /* 4. FIFO overflow eviction */
    for (uint32_t i = 0U; i < (PROTO_HISTORY_CAPACITY + 3U); i++) {
        (void)history_queue_push(1000 + (int64_t)i, 60U, SESSION_TYPE_FOCUS,
                                 SESSION_RESULT_COMPLETED, -1);
    }
    if (history_queue_count() != PROTO_HISTORY_CAPACITY ||
        history_queue_peek(&log) != ERR_OK ||
        log.start_epoch != 1003) {
        ESP_LOGE(TAG, "[FAIL] test_pomodoro_sm: FIFO overflow eviction mismatch");
        ok = false;
    }

    /* Reset cleanly back to initial runtime defaults */
    history_queue_init();
    pomodoro_sm_init(saved_timer);
    s_state_cb = saved_state_cb;
    s_tone_cb = saved_tone_cb;

    if (ok) {
        ESP_LOGI(TAG, "[PASS] test_pomodoro_sm (states, away, completion, abort>=60s, FIFO)");
    }
    return ok;
}
