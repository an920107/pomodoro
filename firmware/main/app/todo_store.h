#ifndef TODO_STORE_H
#define TODO_STORE_H

#include <stdbool.h>
#include <stdint.h>

#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Static To-Do List Store (max PROTO_MAX_TODOS = 10 items)
 * Maintains stable uint16_t IDs across updates, deletes, and swaps.
 */

typedef void (*todo_store_change_cb_t)(void);

void todo_store_init(void);
void todo_store_set_change_cb(todo_store_change_cb_t cb);

uint8_t todo_store_len(void);
uint16_t todo_store_next_id(void);

proto_err_t todo_store_get(int32_t index, pomodoro_todo_t *out);
proto_err_t todo_store_append(const char *title,
                              uint8_t *out_idx,
                              uint16_t *out_id,
                              uint8_t *out_len);
proto_err_t todo_store_update(int32_t index,
                              const char *opt_title,
                              bool has_done,
                              bool done);
proto_err_t todo_store_delete(int32_t index, uint8_t *out_len);
proto_err_t todo_store_swap(int32_t i, int32_t j);

void todo_store_export_raw(pomodoro_todo_t *out_items,
                           uint8_t *out_len,
                           uint16_t *out_next_id);
void todo_store_import_raw(const pomodoro_todo_t *items,
                           uint8_t len,
                           uint16_t next_id);

bool todo_store_selftest(void);

#ifdef __cplusplus
}
#endif

#endif /* TODO_STORE_H */
