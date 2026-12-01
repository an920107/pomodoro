#ifndef K_PORT_H
#define K_PORT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * BSP Port Layer for ESP32-C6 (ESP-IDF v5.4.5)
 * Isolates hardware timer (GPTimer), critical sections, and CPU idle wait
 * so the Mini-Kernel remains cleanly separated from vendor SDK primitives.
 */

typedef void (*k_systick_isr_cb_t)(void);

void k_port_enter_critical(void);
void k_port_exit_critical(void);
void k_port_enter_critical_isr(void);
void k_port_exit_critical_isr(void);

uint64_t k_port_time_us(void);

void k_port_bind_sched_context(void);
void k_port_wake(void);
void k_port_wake_from_isr(void);
void k_port_cpu_idle(uint32_t max_wait_ms);

bool k_port_systick_start(k_systick_isr_cb_t cb);
void k_port_systick_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* K_PORT_H */
