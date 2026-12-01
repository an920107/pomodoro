#ifndef UI_RENDERER_H
#define UI_RENDERER_H

#ifdef __cplusplus
extern "C" {
#endif

/*
 * OLED UI Renderer (Mode A: Countdown, Mode B: To-Do List)
 * Runs cooperatively inside Mini-Kernel 200ms ui_render task using dirty-flag updates.
 */

typedef enum {
    UI_MODE_COUNTDOWN = 0,
    UI_MODE_TODO = 1,
} ui_mode_t;

void ui_renderer_init(void);
void ui_renderer_toggle_mode(void);
ui_mode_t ui_renderer_get_mode(void);
void ui_renderer_mark_dirty(void);
void ui_renderer_tick_200ms(void);

#ifdef __cplusplus
}
#endif

#endif /* UI_RENDERER_H */
