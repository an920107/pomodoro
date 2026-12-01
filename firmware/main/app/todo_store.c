#include "todo_store.h"

#include <string.h>

#include "esp_log.h"

static const char *TAG = "todo_store";

static pomodoro_todo_t s_items[PROTO_MAX_TODOS];
static uint8_t s_len = 0U;
static uint16_t s_next_id = 1U;
static todo_store_change_cb_t s_change_cb = NULL;

static void notify_changed(void)
{
    if (s_change_cb != NULL) {
        s_change_cb();
    }
}

void todo_store_init(void)
{
    memset(s_items, 0, sizeof(s_items));
    s_len = 0U;
    s_next_id = 1U;
}

void todo_store_set_change_cb(todo_store_change_cb_t cb)
{
    s_change_cb = cb;
}

uint8_t todo_store_len(void)
{
    return s_len;
}

uint16_t todo_store_next_id(void)
{
    return s_next_id;
}

proto_err_t todo_store_get(int32_t index, pomodoro_todo_t *out)
{
    if (out == NULL) {
        return ERR_INVALID_PARAM;
    }
    if (index < 0 || index >= (int32_t)s_len) {
        return ERR_TODO_OUT_OF_RANGE;
    }
    *out = s_items[index];
    return ERR_OK;
}

proto_err_t todo_store_append(const char *title,
                              uint8_t *out_idx,
                              uint16_t *out_id,
                              uint8_t *out_len)
{
    if (!proto_is_valid_todo_title(title)) {
        return ERR_TODO_INVALID_TITLE;
    }
    if (s_len >= PROTO_MAX_TODOS) {
        return ERR_TODO_FULL;
    }

    uint8_t idx = s_len;
    uint16_t id = s_next_id++;
    if (s_next_id == 0U) {
        s_next_id = 1U;
    }

    size_t title_len = strlen(title);
    memset(&s_items[idx], 0, sizeof(s_items[idx]));
    s_items[idx].id = id;
    memcpy(s_items[idx].title, title, title_len);
    s_items[idx].title[title_len] = '\0';
    s_items[idx].done = false;
    s_len++;

    if (out_idx != NULL) {
        *out_idx = idx;
    }
    if (out_id != NULL) {
        *out_id = id;
    }
    if (out_len != NULL) {
        *out_len = s_len;
    }

    ESP_LOGI(TAG, "Appended todo[%u] id=%u title='%s' (len=%u)",
             (unsigned)idx, (unsigned)id, s_items[idx].title, (unsigned)s_len);
    notify_changed();
    return ERR_OK;
}

proto_err_t todo_store_update(int32_t index,
                              const char *opt_title,
                              bool has_done,
                              bool done)
{
    if (index < 0 || index >= (int32_t)s_len) {
        return ERR_TODO_OUT_OF_RANGE;
    }
    if (opt_title == NULL && !has_done) {
        return ERR_INVALID_PARAM;
    }
    if (opt_title != NULL && !proto_is_valid_todo_title(opt_title)) {
        return ERR_TODO_INVALID_TITLE;
    }

    if (opt_title != NULL) {
        size_t title_len = strlen(opt_title);
        memset(s_items[index].title, 0, sizeof(s_items[index].title));
        memcpy(s_items[index].title, opt_title, title_len);
        s_items[index].title[title_len] = '\0';
    }
    if (has_done) {
        s_items[index].done = done;
    }

    ESP_LOGI(TAG, "Updated todo[%ld] id=%u title='%s' done=%s",
             (long)index, (unsigned)s_items[index].id,
             s_items[index].title, s_items[index].done ? "true" : "false");
    notify_changed();
    return ERR_OK;
}

proto_err_t todo_store_delete(int32_t index, uint8_t *out_len)
{
    if (index < 0 || index >= (int32_t)s_len) {
        return ERR_TODO_OUT_OF_RANGE;
    }

    uint16_t deleted_id = s_items[index].id;
    for (uint8_t k = (uint8_t)index; (k + 1U) < s_len; k++) {
        s_items[k] = s_items[k + 1U];
    }
    s_len--;
    memset(&s_items[s_len], 0, sizeof(s_items[s_len]));

    if (out_len != NULL) {
        *out_len = s_len;
    }

    ESP_LOGI(TAG, "Deleted todo[%ld] id=%u (len=%u)",
             (long)index, (unsigned)deleted_id, (unsigned)s_len);
    notify_changed();
    return ERR_OK;
}

proto_err_t todo_store_swap(int32_t i, int32_t j)
{
    if (i < 0 || i >= (int32_t)s_len || j < 0 || j >= (int32_t)s_len) {
        return ERR_TODO_OUT_OF_RANGE;
    }
    if (i != j) {
        pomodoro_todo_t tmp = s_items[i];
        s_items[i] = s_items[j];
        s_items[j] = tmp;

        ESP_LOGI(TAG, "Swapped todo[%ld] <-> todo[%ld]", (long)i, (long)j);
        notify_changed();
    }
    return ERR_OK;
}

void todo_store_export_raw(pomodoro_todo_t *out_items,
                           uint8_t *out_len,
                           uint16_t *out_next_id)
{
    if (out_items != NULL && s_len > 0U) {
        memcpy(out_items, s_items, (size_t)s_len * sizeof(pomodoro_todo_t));
    }
    if (out_len != NULL) {
        *out_len = s_len;
    }
    if (out_next_id != NULL) {
        *out_next_id = s_next_id;
    }
}

void todo_store_import_raw(const pomodoro_todo_t *items,
                           uint8_t len,
                           uint16_t next_id)
{
    todo_store_init();

    if (items != NULL) {
        uint8_t count = (len > PROTO_MAX_TODOS) ? PROTO_MAX_TODOS : len;
        for (uint8_t i = 0U; i < count; i++) {
            pomodoro_todo_t candidate = items[i];
            candidate.title[PROTO_TODO_TITLE_MAX_LEN] = '\0';
            if (candidate.id != 0U && proto_is_valid_todo_title(candidate.title)) {
                s_items[s_len++] = candidate;
            }
        }
    }

    s_next_id = (next_id == 0U) ? 1U : next_id;
    for (uint8_t i = 0U; i < s_len; i++) {
        if (s_items[i].id >= s_next_id) {
            s_next_id = (uint16_t)(s_items[i].id + 1U);
            if (s_next_id == 0U) {
                s_next_id = 1U;
            }
        }
    }
}

bool todo_store_selftest(void)
{
    ESP_LOGI(TAG, "Running To-Do store self-test...");
    todo_store_change_cb_t saved_cb = s_change_cb;
    s_change_cb = NULL;
    todo_store_init();

    bool ok = true;
    uint8_t idx = 0U;
    uint16_t id = 0U;
    uint8_t len = 0U;

    /* Invalid titles: empty, > 24 chars, non-ASCII */
    if (todo_store_append("", &idx, &id, &len) != ERR_TODO_INVALID_TITLE ||
        todo_store_append("1234567890123456789012345", &idx, &id, &len) != ERR_TODO_INVALID_TITLE ||
        todo_store_append("Test\xE4\xB8\xAD", &idx, &id, &len) != ERR_TODO_INVALID_TITLE) {
        ESP_LOGE(TAG, "[FAIL] todo_store: invalid title check failed");
        ok = false;
    }

    /* Append up to PROTO_MAX_TODOS (10), then 11th must return ERR_TODO_FULL */
    for (uint8_t i = 0U; i < PROTO_MAX_TODOS; i++) {
        char title[16];
        title[0] = 'T';
        title[1] = (char)('0' + (i / 10U));
        title[2] = (char)('0' + (i % 10U));
        title[3] = '\0';
        if (todo_store_append(title, &idx, &id, &len) != ERR_OK ||
            idx != i || len != (i + 1U)) {
            ESP_LOGE(TAG, "[FAIL] todo_store: append failed at %u", (unsigned)i);
            ok = false;
            break;
        }
    }

    if (todo_store_append("Overflow", &idx, &id, &len) != ERR_TODO_FULL) {
        ESP_LOGE(TAG, "[FAIL] todo_store: 11th append did not return ERR_TODO_FULL");
        ok = false;
    }

    /* Range checks, partial updates, swap preserving IDs, delete shifting */
    pomodoro_todo_t item;
    if (todo_store_get(-1, &item) != ERR_TODO_OUT_OF_RANGE ||
        todo_store_get(PROTO_MAX_TODOS, &item) != ERR_TODO_OUT_OF_RANGE ||
        todo_store_get(0, &item) != ERR_OK) {
        ESP_LOGE(TAG, "[FAIL] todo_store: get/range check failed");
        ok = false;
    }

    uint16_t id0 = item.id;
    if (todo_store_update(0, "Updated Zero", false, false) != ERR_OK ||
        todo_store_update(0, NULL, true, true) != ERR_OK ||
        todo_store_update(0, NULL, false, false) != ERR_INVALID_PARAM ||
        todo_store_get(0, &item) != ERR_OK ||
        strcmp(item.title, "Updated Zero") != 0 ||
        !item.done ||
        item.id != id0) {
        ESP_LOGE(TAG, "[FAIL] todo_store: update failed");
        ok = false;
    }

    pomodoro_todo_t item2;
    (void)todo_store_get(2, &item2);
    uint16_t id2 = item2.id;
    if (todo_store_swap(0, 2) != ERR_OK ||
        todo_store_get(0, &item) != ERR_OK ||
        todo_store_get(2, &item2) != ERR_OK ||
        item.id != id2 ||
        item2.id != id0) {
        ESP_LOGE(TAG, "[FAIL] todo_store: swap failed");
        ok = false;
    }

    if (todo_store_delete(0, &len) != ERR_OK ||
        len != (PROTO_MAX_TODOS - 1U) ||
        todo_store_get(1, &item) != ERR_OK ||
        item.id != id0) {
        ESP_LOGE(TAG, "[FAIL] todo_store: delete shift failed");
        ok = false;
    }

    todo_store_init();
    s_change_cb = saved_cb;

    if (ok) {
        ESP_LOGI(TAG, "[PASS] test_todo_store (CRUD, ASCII/len, full=10, swap, delete)");
    }
    return ok;
}
