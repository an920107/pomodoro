#include "history_queue.h"

#include <inttypes.h>
#include <string.h>

#include "esp_log.h"

static const char *TAG = "history_q";

static pomodoro_session_log_t s_slots[PROTO_HISTORY_CAPACITY];
static uint16_t s_head = 0U;
static uint16_t s_tail = 0U;
static uint16_t s_count = 0U;
static uint32_t s_next_log_id = 1U;
static history_queue_change_cb_t s_change_cb = NULL;

void history_queue_init(void)
{
    memset(s_slots, 0, sizeof(s_slots));
    s_head = 0U;
    s_tail = 0U;
    s_count = 0U;
    s_next_log_id = 1U;
}

void history_queue_set_change_cb(history_queue_change_cb_t cb)
{
    s_change_cb = cb;
}

uint32_t history_queue_push(int64_t start_epoch,
                            uint32_t duration_sec,
                            session_type_t type,
                            session_result_t result,
                            int32_t todo_id)
{
    if (s_count >= PROTO_HISTORY_CAPACITY) {
        ESP_LOGW(TAG, "History queue full (%u), evicting oldest log_id=%" PRIu32,
                 (unsigned)PROTO_HISTORY_CAPACITY, s_slots[s_tail].log_id);
        s_tail = (uint16_t)((s_tail + 1U) % PROTO_HISTORY_CAPACITY);
        s_count--;
    }

    uint32_t assigned_id = s_next_log_id++;
    if (s_next_log_id == 0U) {
        s_next_log_id = 1U;
    }

    s_slots[s_head] = (pomodoro_session_log_t){
        .log_id = assigned_id,
        .start_epoch = start_epoch,
        .duration_sec = duration_sec,
        .type = type,
        .result = result,
        .todo_id = todo_id,
    };
    s_head = (uint16_t)((s_head + 1U) % PROTO_HISTORY_CAPACITY);
    s_count++;

    ESP_LOGI(TAG, "Pushed log #%" PRIu32 " (type=%d res=%d dur=%" PRIu32 " todo=%" PRId32 " q=%u)",
             assigned_id, (int)type, (int)result, duration_sec, todo_id, (unsigned)s_count);

    if (s_change_cb != NULL) {
        s_change_cb();
    }
    return assigned_id;
}

proto_err_t history_queue_peek(pomodoro_session_log_t *out)
{
    if (out == NULL) {
        return ERR_INVALID_PARAM;
    }
    if (s_count == 0U) {
        return ERR_HIST_EMPTY;
    }
    *out = s_slots[s_tail];
    return ERR_OK;
}

proto_err_t history_queue_ack(uint32_t log_id, uint16_t *out_remaining)
{
    if (s_count == 0U) {
        return ERR_HIST_EMPTY;
    }
    if (s_slots[s_tail].log_id != log_id) {
        ESP_LOGW(TAG, "ACK mismatch: expected #%" PRIu32 ", got #%" PRIu32,
                 s_slots[s_tail].log_id, log_id);
        return ERR_HIST_ID_MISMATCH;
    }

    s_tail = (uint16_t)((s_tail + 1U) % PROTO_HISTORY_CAPACITY);
    s_count--;

    if (out_remaining != NULL) {
        *out_remaining = s_count;
    }

    ESP_LOGI(TAG, "ACKed log #%" PRIu32 ", remaining=%u", log_id, (unsigned)s_count);

    if (s_change_cb != NULL) {
        s_change_cb();
    }
    return ERR_OK;
}

uint16_t history_queue_count(void)
{
    return s_count;
}

uint32_t history_queue_next_id(void)
{
    return s_next_log_id;
}

void history_queue_export_linear(pomodoro_session_log_t *out_items,
                                 uint16_t *out_count,
                                 uint32_t *out_next_id)
{
    if (out_items != NULL) {
        for (uint16_t i = 0U; i < s_count; i++) {
            uint16_t idx = (uint16_t)((s_tail + i) % PROTO_HISTORY_CAPACITY);
            out_items[i] = s_slots[idx];
        }
    }
    if (out_count != NULL) {
        *out_count = s_count;
    }
    if (out_next_id != NULL) {
        *out_next_id = s_next_log_id;
    }
}

void history_queue_import_linear(const pomodoro_session_log_t *items,
                                 uint16_t count,
                                 uint32_t next_id)
{
    history_queue_init();

    if (items != NULL && count > 0U) {
        uint16_t n = (count > PROTO_HISTORY_CAPACITY) ? PROTO_HISTORY_CAPACITY : count;
        for (uint16_t i = 0U; i < n; i++) {
            s_slots[i] = items[i];
        }
        s_tail = 0U;
        s_count = n;
        s_head = (uint16_t)(n % PROTO_HISTORY_CAPACITY);
    }

    s_next_log_id = (next_id == 0U) ? 1U : next_id;
    for (uint16_t i = 0U; i < s_count; i++) {
        if (s_slots[i].log_id >= s_next_log_id) {
            s_next_log_id = s_slots[i].log_id + 1U;
            if (s_next_log_id == 0U) {
                s_next_log_id = 1U;
            }
        }
    }
}
