#ifndef PROTOCOL_H
#define PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Smart Pomodoro BLE & Application Protocol Definitions (v1.2)
 * Single Source of Truth aligned with docs/spec.md and
 * app/lib/core/protocol/protocol_constants.dart.
 */

/* =========================================================================
 * BLE GAP / GATT Parameters
 * ========================================================================= */
#define PROTO_DEVICE_NAME_DEFAULT   "SmartPomodoro"
#define PROTO_DEVICE_NAME_PREFIX    "Pomodoro_"
#define PROTO_TARGET_MTU            512

#define PROTO_SERVICE_UUID_STR      "a0b1c2d3-e4f5-4678-9abc-def012345600"
#define PROTO_RPC_CHAR_UUID_STR     "a0b1c2d3-e4f5-4678-9abc-def012345601"
#define PROTO_STATUS_CHAR_UUID_STR  "a0b1c2d3-e4f5-4678-9abc-def012345602"

/* NimBLE little-endian 128-bit UUID bytes for BLE_UUID128_INIT(...) */
#define PROTO_UUID128_SERVICE_BYTES \
    0x00, 0x56, 0x34, 0x12, 0xf0, 0xde, 0xbc, 0x9a, \
    0x78, 0x46, 0xf5, 0xe4, 0xd3, 0xc2, 0xb1, 0xa0

#define PROTO_UUID128_RPC_BYTES \
    0x01, 0x56, 0x34, 0x12, 0xf0, 0xde, 0xbc, 0x9a, \
    0x78, 0x46, 0xf5, 0xe4, 0xd3, 0xc2, 0xb1, 0xa0

#define PROTO_UUID128_STATUS_BYTES \
    0x02, 0x56, 0x34, 0x12, 0xf0, 0xde, 0xbc, 0x9a, \
    0x78, 0x46, 0xf5, 0xe4, 0xd3, 0xc2, 0xb1, 0xa0

/* =========================================================================
 * Packet & ASCII Limits
 * ========================================================================= */
#define PROTO_MAX_PACKET_BYTES      120     /* Payload must be strictly < 120 bytes (1..119) */
#define PROTO_ASCII_MIN             0x20
#define PROTO_ASCII_MAX             0x7E

/* =========================================================================
 * Configuration Bounds & Defaults
 * ========================================================================= */
#define PROTO_FOCUS_MIN_MIN         1
#define PROTO_FOCUS_MIN_MAX         120
#define PROTO_FOCUS_MIN_DEFAULT     25

#define PROTO_BREAK_MIN_MIN         1
#define PROTO_BREAK_MIN_MAX         60
#define PROTO_BREAK_MIN_DEFAULT     5

#define PROTO_AWAY_CM_MIN           20
#define PROTO_AWAY_CM_MAX           300
#define PROTO_AWAY_CM_DEFAULT       80

#define PROTO_AWAY_GRACE_MIN        1
#define PROTO_AWAY_GRACE_MAX        60
#define PROTO_AWAY_GRACE_DEFAULT    5

#define PROTO_RETURN_CONFIRM_SEC    2
#define PROTO_HYSTERESIS_CM         5
#define PROTO_MIN_ABORT_LOG_SEC     60

/* =========================================================================
 * To-Do & History Queue Limits
 * ========================================================================= */
#define PROTO_MAX_TODOS             10
#define PROTO_TODO_TITLE_MIN_LEN    1
#define PROTO_TODO_TITLE_MAX_LEN    24
#define PROTO_UNBOUND_TODO_ID       (-1)

#define PROTO_HISTORY_CAPACITY      32

/* =========================================================================
 * Enums (Numeric values match docs/spec.md v1.2)
 * ========================================================================= */
typedef enum {
    POMODORO_STATE_IDLE               = 0,
    POMODORO_STATE_FOCUS_RUNNING      = 1,
    POMODORO_STATE_FOCUS_PAUSED_USER  = 2,
    POMODORO_STATE_FOCUS_PAUSED_AWAY  = 3,
    POMODORO_STATE_BREAK_RUNNING      = 4,
    POMODORO_STATE_BREAK_PAUSED_USER  = 5,
} pomodoro_state_t;

typedef enum {
    EVT_STATUS         = 1,
    CMD_SYNC_TIME      = 10,
    CMD_START_FOCUS    = 11,
    CMD_START_BREAK    = 12,
    CMD_PAUSE          = 13,
    CMD_RESUME         = 14,
    CMD_STOP           = 15,
    CMD_CFG_GET        = 100,
    CMD_CFG_SET        = 101,
    CMD_TODO_GET_LEN   = 200,
    CMD_TODO_GET       = 201,
    CMD_TODO_APPEND    = 202,
    CMD_TODO_UPDATE    = 203,
    CMD_TODO_DELETE    = 204,
    CMD_TODO_SWAP      = 205,
    CMD_HIST_PEEK      = 300,
    CMD_HIST_ACK       = 301,
} proto_cmd_t;

typedef enum {
    ERR_OK                 = 0,
    ERR_INVALID_JSON       = 1,
    ERR_UNKNOWN_CMD        = 2,
    ERR_INVALID_PARAM      = 3,
    ERR_INVALID_STATE      = 4,
    ERR_TODO_FULL          = 10,
    ERR_TODO_OUT_OF_RANGE  = 11,
    ERR_TODO_INVALID_TITLE = 12,
    ERR_HIST_EMPTY         = 20,
    ERR_HIST_ID_MISMATCH   = 21,
} proto_err_t;

typedef enum {
    SESSION_TYPE_FOCUS = 0,
    SESSION_TYPE_BREAK = 1,
} session_type_t;

typedef enum {
    SESSION_RESULT_COMPLETED = 0,
    SESSION_RESULT_ABORTED   = 1,
} session_result_t;

/* =========================================================================
 * Core Domain Structs
 * ========================================================================= */
typedef struct {
    uint16_t focus_min;
    uint16_t break_min;
    bool mute;
    uint16_t away_cm;
    uint16_t away_grace;
} pomodoro_config_t;

typedef struct {
    uint16_t id;
    char title[PROTO_TODO_TITLE_MAX_LEN + 1];
    bool done;
} pomodoro_todo_t;

typedef struct {
    uint32_t log_id;
    int64_t start_epoch;    /* 0 if time not yet synced */
    uint32_t duration_sec;
    session_type_t type;
    session_result_t result;
    int32_t todo_id;        /* -1 if unbound */
} pomodoro_session_log_t;

typedef struct {
    pomodoro_state_t state;
    uint32_t remaining_sec;
    uint32_t total_sec;
    bool away;
    int32_t todo_id;        /* -1 if unbound */
    uint16_t unsynced_count;
} pomodoro_status_t;

/* =========================================================================
 * Inline Validation Helpers
 * ========================================================================= */
static inline bool proto_is_printable_ascii(const char *buf, size_t len)
{
    if (buf == NULL) {
        return false;
    }
    for (size_t i = 0; i < len; i++) {
        uint8_t c = (uint8_t)buf[i];
        if (c < PROTO_ASCII_MIN || c > PROTO_ASCII_MAX) {
            return false;
        }
    }
    return true;
}

static inline bool proto_is_valid_todo_title(const char *title)
{
    if (title == NULL) {
        return false;
    }
    size_t len = strlen(title);
    if (len < PROTO_TODO_TITLE_MIN_LEN || len > PROTO_TODO_TITLE_MAX_LEN) {
        return false;
    }
    return proto_is_printable_ascii(title, len);
}

#ifdef __cplusplus
}
#endif

#endif /* PROTOCOL_H */
