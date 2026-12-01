#ifndef DISPLAY_OLED_H
#define DISPLAY_OLED_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 128x64 Monochrome OLED Driver (SSD1309 4-wire SPI / SSD1306 I2C / NONE)
 * Uses a static 1024-byte framebuffer (zero heap allocation).
 */

#define OLED_WIDTH  128
#define OLED_HEIGHT 64
#define OLED_PAGES  (OLED_HEIGHT / 8)

bool display_oled_init(void);
bool display_oled_is_ready(void);

void display_oled_clear(void);
void display_oled_set_pixel(int x, int y, bool on);
void display_oled_draw_hline(int x, int y, int w, bool on);
void display_oled_draw_rect(int x, int y, int w, int h, bool on);
void display_oled_fill_rect(int x, int y, int w, int h, bool on);

void display_oled_draw_char(int x, int y, char c, uint8_t scale, bool on);
void display_oled_draw_text(int x, int y, const char *str, uint8_t scale, bool on);
void display_oled_draw_big_time(int x, int y, uint32_t total_sec);

void display_oled_flush(void);

#ifdef __cplusplus
}
#endif

#endif /* DISPLAY_OLED_H */
