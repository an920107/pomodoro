#ifndef HISTORY_QUEUE_H
#define HISTORY_QUEUE_H

#include <stdint.h>

#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Static Offline History FIFO Queue (capacity = PROTO_HISTORY_CAPACITY = 32)
 * Stores completed/aborted Pomodoro sessions for reliable BLE sync.
 */

typedef void (*history_queue_change_cb_t)(void);

void history_queue_init(void);
void history_queue_set_change_cb(history_queue_change_cb_t cb);

uint32_t history_queue_push(int64_t start_epoch,
                            uint32_t duration_sec,
                            session_type_t type,
                            session_result_t result,
                            int32_t todo_id);

proto_err_t history_queue_peek(pomodoro_session_log_t *out);
proto_err_t history_queue_ack(uint32_t log_id, uint16_t *out_remaining);

uint16_t history_queue_count(void);
uint32_t history_queue_next_id(void);

void history_queue_export_linear(pomodoro_session_log_t *out_items,
                                 uint16_t *out_count,
                                 uint32_t *out_next_id);
void history_queue_import_linear(const pomodoro_session_log_t *items,
                                 uint16_t count,
                                 uint32_t next_id);

#ifdef __cplusplus
}
#endif

#endif /* HISTORY_QUEUE_H */
