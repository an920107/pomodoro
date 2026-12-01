#ifndef IO_PERIPH_H
#define IO_PERIPH_H

#include "k_sched.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Non-Blocking Hardware IO Driver (LED, Buzzer, ISR-Debounced Button)
 * Runs cooperatively via Mini-Kernel 20ms io_poll task + GPIO edge ISR.
 */

typedef enum {
    IO_LED_OFF = 0,
    IO_LED_SOLID = 1,
    IO_LED_BLINK_SLOW = 2,
} io_led_mode_t;

typedef enum {
    IO_TONE_NONE = 0,
    IO_TONE_START = 1,
    IO_TONE_END = 2,
    IO_TONE_ACK = 3,
} io_tone_t;

void io_periph_init(k_task_id_t io_task_id);
void io_periph_set_led_mode(io_led_mode_t mode);
void io_periph_play_tone(io_tone_t tone);
void io_periph_stop_tone(void);
void io_periph_tick_20ms(void);

#ifdef __cplusplus
}
#endif

#endif /* IO_PERIPH_H */
