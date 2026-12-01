#include "ui_renderer.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "ble_service.h"
#include "display_oled.h"
#include "k_sched.h"
#include "pomodoro_sm.h"
#include "protocol.h"
#include "todo_store.h"

#define UI_TODO_PER_PAGE    4U
#define UI_TODO_PAGE_MS     4000U

static ui_mode_t s_mode = UI_MODE_COUNTDOWN;
static uint8_t s_todo_page = 0U;
static uint32_t s_last_page_ms = 0U;
static bool s_dirty = true;

static const char *state_label(pomodoro_state_t st)
{
    switch (st) {
    case POMODORO_STATE_IDLE:
        return "IDLE";
    case POMODORO_STATE_FOCUS_RUNNING:
        return "FOCUS";
    case POMODORO_STATE_FOCUS_PAUSED_USER:
        return "PAUSE";
    case POMODORO_STATE_FOCUS_PAUSED_AWAY:
        return "AWAY!";
    case POMODORO_STATE_BREAK_RUNNING:
        return "BREAK";
    case POMODORO_STATE_BREAK_PAUSED_USER:
        return "B-PAUS";
    default:
        return "IDLE";
    }
}

static void draw_top_badges(bool muted, bool ble_connected)
{
    if (muted) {
        display_oled_fill_rect(103, 0, 9, 9, true);
        display_oled_draw_text(105, 1, "M", 1U, false);
    }
    if (ble_connected) {
        display_oled_fill_rect(114, 0, 14, 9, true);
        display_oled_draw_text(115, 1, "BT", 1U, false);
    } else {
        display_oled_draw_text(114, 1, "--", 1U, true);
    }
}

static bool find_todo_title_by_id(int32_t todo_id, char *out, size_t out_size)
{
    if (todo_id < 0 || out == NULL || out_size == 0U) {
        return false;
    }
    uint8_t len = todo_store_len();
    for (uint8_t i = 0U; i < len; i++) {
        pomodoro_todo_t item;
        if (todo_store_get((int32_t)i, &item) == ERR_OK &&
            (int32_t)item.id == todo_id) {
            snprintf(out, out_size, "%.21s", item.title);
            return true;
        }
    }
    return false;
}

static void render_countdown(const pomodoro_status_t *st,
                             const pomodoro_config_t *cfg,
                             bool ble_connected)
{
    display_oled_draw_text(2, 1, state_label(st->state), 1U, true);
    draw_top_badges(cfg->mute, ble_connected);
    display_oled_draw_hline(0, 11, OLED_WIDTH, true);

    uint32_t display_sec = (st->state == POMODORO_STATE_IDLE)
                               ? ((uint32_t)cfg->focus_min * 60U)
                               : st->remaining_sec;
    int time_x = (display_sec >= 6000U) ? 10 : 14;
    display_oled_draw_big_time(time_x, 16, display_sec);

    char footer[24];
    if (st->state != POMODORO_STATE_IDLE && st->total_sec > 0U) {
        display_oled_draw_rect(2, 48, 124, 5, true);
        uint32_t elapsed = (st->total_sec >= st->remaining_sec)
                               ? (st->total_sec - st->remaining_sec)
                               : 0U;
        int fill_w = (int)((elapsed * 120U) / st->total_sec);
        if (fill_w > 0) {
            display_oled_fill_rect(4, 49, fill_w, 3, true);
        }

        if (st->state == POMODORO_STATE_FOCUS_PAUSED_AWAY) {
            snprintf(footer, sizeof(footer), "AWAY! RETURN TO RESUME");
        } else if (st->todo_id >= 0 &&
                   find_todo_title_by_id(st->todo_id, footer, sizeof(footer))) {
            /* footer already populated with bound todo title */
        } else if (st->state == POMODORO_STATE_FOCUS_PAUSED_USER) {
            snprintf(footer, sizeof(footer), "PAUSED");
        } else if (st->state == POMODORO_STATE_BREAK_RUNNING ||
                   st->state == POMODORO_STATE_BREAK_PAUSED_USER) {
            snprintf(footer, sizeof(footer), "BREAK TIME");
        } else {
            snprintf(footer, sizeof(footer), "FOCUS SESSION");
        }
        display_oled_draw_text(2, 56, footer, 1U, true);
    } else {
        snprintf(footer, sizeof(footer), "TODO:%u  LOG:%u",
                 (unsigned)todo_store_len(), (unsigned)st->unsynced_count);
        display_oled_draw_text(2, 55, footer, 1U, true);
    }
}

static void render_todo_list(const pomodoro_status_t *st,
                             const pomodoro_config_t *cfg,
                             bool ble_connected)
{
    uint8_t len = todo_store_len();
    uint8_t total_pages = (len == 0U)
                              ? 1U
                              : (uint8_t)((len + UI_TODO_PER_PAGE - 1U) / UI_TODO_PER_PAGE);
    if (s_todo_page >= total_pages) {
        s_todo_page = 0U;
    }

    char hdr[24];
    if (total_pages > 1U) {
        snprintf(hdr, sizeof(hdr), "TODO %u/%u P%u/%u",
                 (unsigned)len, (unsigned)PROTO_MAX_TODOS,
                 (unsigned)(s_todo_page + 1U), (unsigned)total_pages);
    } else {
        snprintf(hdr, sizeof(hdr), "TODO (%u/%u)",
                 (unsigned)len, (unsigned)PROTO_MAX_TODOS);
    }
    display_oled_draw_text(2, 1, hdr, 1U, true);
    draw_top_badges(cfg->mute, ble_connected);
    display_oled_draw_hline(0, 11, OLED_WIDTH, true);

    if (len == 0U) {
        display_oled_draw_text(22, 26, "No To-Do Items", 1U, true);
        display_oled_draw_text(13, 40, "Add via Phone App", 1U, true);
        return;
    }

    uint8_t start = (uint8_t)(s_todo_page * UI_TODO_PER_PAGE);
    for (uint8_t row = 0U; row < UI_TODO_PER_PAGE; row++) {
        uint8_t idx = (uint8_t)(start + row);
        if (idx >= len) {
            break;
        }

        pomodoro_todo_t item;
        if (todo_store_get((int32_t)idx, &item) != ERR_OK) {
            continue;
        }

        int y = 15 + (int)row * 12;
        bool active_bound = (st->state != POMODORO_STATE_IDLE &&
                             st->todo_id == (int32_t)item.id);
        char line[24];
        snprintf(line, sizeof(line), "[%c] %.17s",
                 item.done ? 'x' : ' ', item.title);

        if (active_bound) {
            display_oled_fill_rect(0, y - 1, OLED_WIDTH, 9, true);
            display_oled_draw_text(2, y, line, 1U, false);
        } else {
            display_oled_draw_text(2, y, line, 1U, true);
        }
    }
}

static void render_and_flush(void)
{
    pomodoro_status_t st;
    pomodoro_config_t cfg;
    pomodoro_sm_get_status(&st);
    pomodoro_sm_get_config(&cfg);
    bool ble_connected = ble_service_is_connected();

    display_oled_clear();
    if (s_mode == UI_MODE_COUNTDOWN) {
        render_countdown(&st, &cfg, ble_connected);
    } else {
        render_todo_list(&st, &cfg, ble_connected);
    }
    display_oled_flush();
    s_dirty = false;
}

void ui_renderer_init(void)
{
    s_mode = UI_MODE_COUNTDOWN;
    s_todo_page = 0U;
    s_last_page_ms = k_sched_now_ms();
    s_dirty = true;

    if (display_oled_is_ready()) {
        render_and_flush();
    }
}

void ui_renderer_toggle_mode(void)
{
    s_mode = (s_mode == UI_MODE_COUNTDOWN) ? UI_MODE_TODO : UI_MODE_COUNTDOWN;
    s_todo_page = 0U;
    s_last_page_ms = k_sched_now_ms();
    s_dirty = true;
}

ui_mode_t ui_renderer_get_mode(void)
{
    return s_mode;
}

void ui_renderer_mark_dirty(void)
{
    s_dirty = true;
}

void ui_renderer_tick_200ms(void)
{
    if (!display_oled_is_ready()) {
        return;
    }

    if (s_mode == UI_MODE_TODO) {
        uint8_t len = todo_store_len();
        if (len > UI_TODO_PER_PAGE) {
            uint32_t now = k_sched_now_ms();
            if ((now - s_last_page_ms) >= UI_TODO_PAGE_MS) {
                uint8_t total_pages = (uint8_t)((len + UI_TODO_PER_PAGE - 1U) / UI_TODO_PER_PAGE);
                s_todo_page = (uint8_t)((s_todo_page + 1U) % total_pages);
                s_last_page_ms = now;
                s_dirty = true;
            }
        }
    }

    if (s_dirty) {
        render_and_flush();
    }
}
