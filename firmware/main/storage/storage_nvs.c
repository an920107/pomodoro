#include "storage_nvs.h"

#include <inttypes.h>
#include <string.h>

#include "esp_log.h"
#include "nvs.h"

#include "history_queue.h"
#include "todo_store.h"

static const char *TAG = "storage_nvs";

#define NVS_NAMESPACE       "pomodoro"
#define NVS_KEY_CFG         "cfg"
#define NVS_KEY_TODOS       "todos"
#define NVS_KEY_HIST        "hist"

#define NVS_BLOB_VERSION    1U
#define NVS_MAGIC_CFG       0x504D4346UL
#define NVS_MAGIC_TODOS     0x504D5444UL
#define NVS_MAGIC_HIST      0x504D4853UL

typedef struct {
    uint32_t magic;
    uint16_t version;
    uint16_t reserved;
} nvs_blob_hdr_t;

typedef struct {
    nvs_blob_hdr_t hdr;
    pomodoro_config_t cfg;
} nvs_cfg_blob_t;

typedef struct {
    nvs_blob_hdr_t hdr;
    uint8_t len;
    uint8_t reserved;
    uint16_t next_id;
    pomodoro_todo_t items[PROTO_MAX_TODOS];
} nvs_todos_blob_t;

typedef struct {
    nvs_blob_hdr_t hdr;
    uint16_t count;
    uint16_t reserved;
    uint32_t next_id;
    pomodoro_session_log_t items[PROTO_HISTORY_CAPACITY];
} nvs_hist_blob_t;

static nvs_todos_blob_t s_todos_blob;
static nvs_hist_blob_t s_hist_blob;

static bool is_valid_config(const pomodoro_config_t *cfg)
{
    if (cfg == NULL) {
        return false;
    }
    return (cfg->focus_min >= PROTO_FOCUS_MIN_MIN && cfg->focus_min <= PROTO_FOCUS_MIN_MAX) &&
           (cfg->break_min >= PROTO_BREAK_MIN_MIN && cfg->break_min <= PROTO_BREAK_MIN_MAX) &&
           (cfg->away_cm >= PROTO_AWAY_CM_MIN && cfg->away_cm <= PROTO_AWAY_CM_MAX) &&
           (cfg->away_grace >= PROTO_AWAY_GRACE_MIN && cfg->away_grace <= PROTO_AWAY_GRACE_MAX);
}

static bool nvs_read_blob_exact(const char *key, void *dst, size_t expected_size)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return false;
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open(RO) failed for '%s': %s", key, esp_err_to_name(err));
        return false;
    }

    size_t actual_size = expected_size;
    err = nvs_get_blob(handle, key, dst, &actual_size);
    nvs_close(handle);

    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return false;
    }
    if (err != ESP_OK || actual_size != expected_size) {
        ESP_LOGW(TAG, "nvs_get_blob('%s') err=%s size=%u (exp=%u)",
                 key, esp_err_to_name(err), (unsigned)actual_size, (unsigned)expected_size);
        return false;
    }
    return true;
}

static bool nvs_write_blob_exact(const char *key, const void *src, size_t size)
{
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open(RW) failed for '%s': %s", key, esp_err_to_name(err));
        return false;
    }

    err = nvs_set_blob(handle, key, src, size);
    if (err == ESP_OK) {
        err = nvs_commit(handle);
    }
    nvs_close(handle);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_set/commit('%s') failed: %s", key, esp_err_to_name(err));
        return false;
    }
    return true;
}

bool storage_nvs_load_config(pomodoro_config_t *out_cfg)
{
    if (out_cfg == NULL) {
        return false;
    }

    nvs_cfg_blob_t blob;
    memset(&blob, 0, sizeof(blob));
    if (!nvs_read_blob_exact(NVS_KEY_CFG, &blob, sizeof(blob))) {
        return false;
    }

    if (blob.hdr.magic != NVS_MAGIC_CFG ||
        blob.hdr.version != NVS_BLOB_VERSION ||
        !is_valid_config(&blob.cfg)) {
        ESP_LOGW(TAG, "Ignoring invalid NVS config blob");
        return false;
    }

    *out_cfg = blob.cfg;
    ESP_LOGI(TAG, "Loaded NVS config: focus=%u break=%u mute=%s away_cm=%u grace=%u",
             (unsigned)out_cfg->focus_min,
             (unsigned)out_cfg->break_min,
             out_cfg->mute ? "true" : "false",
             (unsigned)out_cfg->away_cm,
             (unsigned)out_cfg->away_grace);
    return true;
}

bool storage_nvs_save_config(const pomodoro_config_t *cfg)
{
    if (!is_valid_config(cfg)) {
        return false;
    }

    nvs_cfg_blob_t blob = {
        .hdr = {
            .magic = NVS_MAGIC_CFG,
            .version = NVS_BLOB_VERSION,
            .reserved = 0U,
        },
        .cfg = *cfg,
    };

    if (!nvs_write_blob_exact(NVS_KEY_CFG, &blob, sizeof(blob))) {
        return false;
    }
    ESP_LOGI(TAG, "Saved NVS config");
    return true;
}

bool storage_nvs_load_todos(void)
{
    memset(&s_todos_blob, 0, sizeof(s_todos_blob));
    if (!nvs_read_blob_exact(NVS_KEY_TODOS, &s_todos_blob, sizeof(s_todos_blob))) {
        return false;
    }

    if (s_todos_blob.hdr.magic != NVS_MAGIC_TODOS ||
        s_todos_blob.hdr.version != NVS_BLOB_VERSION ||
        s_todos_blob.len > PROTO_MAX_TODOS) {
        ESP_LOGW(TAG, "Ignoring invalid NVS todos blob");
        return false;
    }

    todo_store_import_raw(s_todos_blob.items, s_todos_blob.len, s_todos_blob.next_id);
    ESP_LOGI(TAG, "Loaded NVS todos: len=%u next_id=%u",
             (unsigned)todo_store_len(), (unsigned)todo_store_next_id());
    return true;
}

bool storage_nvs_save_todos(void)
{
    memset(&s_todos_blob, 0, sizeof(s_todos_blob));
    s_todos_blob.hdr.magic = NVS_MAGIC_TODOS;
    s_todos_blob.hdr.version = NVS_BLOB_VERSION;
    todo_store_export_raw(s_todos_blob.items, &s_todos_blob.len, &s_todos_blob.next_id);

    if (!nvs_write_blob_exact(NVS_KEY_TODOS, &s_todos_blob, sizeof(s_todos_blob))) {
        return false;
    }
    ESP_LOGI(TAG, "Saved NVS todos (len=%u)", (unsigned)s_todos_blob.len);
    return true;
}

bool storage_nvs_load_history(void)
{
    memset(&s_hist_blob, 0, sizeof(s_hist_blob));
    if (!nvs_read_blob_exact(NVS_KEY_HIST, &s_hist_blob, sizeof(s_hist_blob))) {
        return false;
    }

    if (s_hist_blob.hdr.magic != NVS_MAGIC_HIST ||
        s_hist_blob.hdr.version != NVS_BLOB_VERSION ||
        s_hist_blob.count > PROTO_HISTORY_CAPACITY) {
        ESP_LOGW(TAG, "Ignoring invalid NVS history blob");
        return false;
    }

    history_queue_import_linear(s_hist_blob.items, s_hist_blob.count, s_hist_blob.next_id);
    ESP_LOGI(TAG, "Loaded NVS history: unsynced=%u next_log_id=%" PRIu32,
             (unsigned)history_queue_count(), history_queue_next_id());
    return true;
}

bool storage_nvs_save_history(void)
{
    memset(&s_hist_blob, 0, sizeof(s_hist_blob));
    s_hist_blob.hdr.magic = NVS_MAGIC_HIST;
    s_hist_blob.hdr.version = NVS_BLOB_VERSION;
    history_queue_export_linear(s_hist_blob.items, &s_hist_blob.count, &s_hist_blob.next_id);

    if (!nvs_write_blob_exact(NVS_KEY_HIST, &s_hist_blob, sizeof(s_hist_blob))) {
        return false;
    }
    ESP_LOGI(TAG, "Saved NVS history (unsynced=%u)", (unsigned)s_hist_blob.count);
    return true;
}
