#include "k_ringbuf.h"

#include <string.h>

#include "esp_attr.h"
#include "k_port.h"

static inline bool IRAM_ATTR ringbuf_push_locked(k_ringbuf_t *rb, const k_event_t *evt)
{
    if (rb->count >= K_RINGBUF_CAPACITY) {
        rb->overflow_count++;
        return false;
    }

    rb->slots[rb->head] = *evt;
    rb->head = (uint16_t)((rb->head + 1U) % K_RINGBUF_CAPACITY);
    rb->count++;
    rb->total_pushed++;
    if (rb->count > rb->peak_count) {
        rb->peak_count = rb->count;
    }
    return true;
}

void k_ringbuf_init(k_ringbuf_t *rb)
{
    if (rb == NULL) {
        return;
    }
    k_port_enter_critical();
    memset(rb, 0, sizeof(*rb));
    k_port_exit_critical();
}

bool k_ringbuf_push(k_ringbuf_t *rb, const k_event_t *evt)
{
    if (rb == NULL || evt == NULL) {
        return false;
    }

    k_port_enter_critical();
    bool ok = ringbuf_push_locked(rb, evt);
    k_port_exit_critical();

    if (ok) {
        k_port_wake();
    }
    return ok;
}

bool IRAM_ATTR k_ringbuf_push_isr(k_ringbuf_t *rb, const k_event_t *evt)
{
    if (rb == NULL || evt == NULL) {
        return false;
    }

    k_port_enter_critical_isr();
    bool ok = ringbuf_push_locked(rb, evt);
    k_port_exit_critical_isr();

    if (ok) {
        k_port_wake_from_isr();
    }
    return ok;
}

bool k_ringbuf_pop(k_ringbuf_t *rb, k_event_t *out_evt)
{
    if (rb == NULL || out_evt == NULL) {
        return false;
    }

    bool ok = false;
    k_port_enter_critical();
    if (rb->count > 0U) {
        *out_evt = rb->slots[rb->tail];
        rb->tail = (uint16_t)((rb->tail + 1U) % K_RINGBUF_CAPACITY);
        rb->count--;
        rb->total_popped++;
        ok = true;
    }
    k_port_exit_critical();
    return ok;
}

uint16_t k_ringbuf_count(const k_ringbuf_t *rb)
{
    if (rb == NULL) {
        return 0U;
    }
    k_port_enter_critical();
    uint16_t count = rb->count;
    k_port_exit_critical();
    return count;
}

void k_ringbuf_get_stats(const k_ringbuf_t *rb, k_ringbuf_stats_t *out)
{
    if (rb == NULL || out == NULL) {
        return;
    }
    k_port_enter_critical();
    out->capacity = K_RINGBUF_CAPACITY;
    out->count = rb->count;
    out->peak_count = rb->peak_count;
    out->overflow_count = rb->overflow_count;
    out->total_pushed = rb->total_pushed;
    out->total_popped = rb->total_popped;
    k_port_exit_critical();
}
