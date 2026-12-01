#ifndef K_RINGBUF_H
#define K_RINGBUF_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * ISR-Safe Fixed-Capacity Event Ring Buffer
 */

#define K_RINGBUF_CAPACITY 32U

typedef enum {
    K_EVT_NONE = 0,
    K_EVT_SELFTEST_PING,
    K_EVT_BLE_CONNECTED,
    K_EVT_BLE_DISCONNECTED,
    K_EVT_BLE_RPC_RX,
    K_EVT_BTN_SHORT_PRESS,
    K_EVT_BTN_LONG_PRESS,
    K_EVT_SENSOR_AWAY,
    K_EVT_SENSOR_PRESENT,
    K_EVT_TIMER_TICK_1S,
    K_EVT_UI_REFRESH,
} k_event_type_t;

typedef struct {
    k_event_type_t type;
    uint32_t timestamp_ms;
    int32_t arg0;
    int32_t arg1;
    void *ptr;
} k_event_t;

typedef struct {
    uint16_t capacity;
    uint16_t count;
    uint16_t peak_count;
    uint32_t overflow_count;
    uint32_t total_pushed;
    uint32_t total_popped;
} k_ringbuf_stats_t;

typedef struct {
    k_event_t slots[K_RINGBUF_CAPACITY];
    uint16_t head;
    uint16_t tail;
    uint16_t count;
    uint16_t peak_count;
    uint32_t overflow_count;
    uint32_t total_pushed;
    uint32_t total_popped;
} k_ringbuf_t;

void k_ringbuf_init(k_ringbuf_t *rb);
bool k_ringbuf_push(k_ringbuf_t *rb, const k_event_t *evt);
bool k_ringbuf_push_isr(k_ringbuf_t *rb, const k_event_t *evt);
bool k_ringbuf_pop(k_ringbuf_t *rb, k_event_t *out_evt);
uint16_t k_ringbuf_count(const k_ringbuf_t *rb);
void k_ringbuf_get_stats(const k_ringbuf_t *rb, k_ringbuf_stats_t *out);

#ifdef __cplusplus
}
#endif

#endif /* K_RINGBUF_H */
