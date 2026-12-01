#ifndef PROTO_HANDLER_H
#define PROTO_HANDLER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Unified ASCII JSON Protocol Layer (docs/spec.md v1.2)
 * Executes inside Mini-Kernel evt_dispatch using cJSON backed by k_mem.
 */

void proto_handler_init(void);
void proto_handler_process_rpc(const char *payload, size_t len);

size_t proto_format_status_json(const pomodoro_status_t *st, char *buf, size_t buf_size);
void proto_publish_status(const pomodoro_status_t *st, bool notify);

bool proto_is_time_synced(void);
int64_t proto_get_unix_epoch(void);
int32_t proto_get_tz_offset(void);

#ifdef __cplusplus
}
#endif

#endif /* PROTO_HANDLER_H */
