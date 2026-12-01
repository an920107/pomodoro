#include "k_selftest.h"

#include <stdint.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "k_mem.h"
#include "k_ringbuf.h"
#include "k_sched.h"

static const char *TAG = "k_selftest";

static bool test_k_mem(void)
{
    k_mem_init();

    void *p0 = k_mem_alloc(16U);
    void *p1 = k_mem_alloc(64U);
    void *p2 = k_mem_alloc(120U);
    void *p3 = k_mem_alloc(200U);

    if (!p0 || !p1 || !p2 || !p3) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem: initial alloc failed");
        return false;
    }

    if ((((uintptr_t)p0 | (uintptr_t)p1 | (uintptr_t)p2 | (uintptr_t)p3) & 0x7U) != 0U) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem: pointer not 8-byte aligned");
        return false;
    }

    memset(p0, 0x11, 16U);
    memset(p1, 0x22, 64U);
    memset(p2, 0x33, 120U);
    memset(p3, 0x44, 200U);

    if (((uint8_t *)p0)[15] != 0x11U || ((uint8_t *)p3)[199] != 0x44U) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem: memory pattern mismatch");
        return false;
    }

    /* Exhaust remaining 11 blocks in the 256B pool (pool 3 has 12 blocks total). */
    void *extra[12] = {0};
    for (int i = 0; i < 11; i++) {
        extra[i] = k_mem_alloc(256U);
        if (extra[i] == NULL) {
            ESP_LOGE(TAG, "[FAIL] test_k_mem: pool 3 exhausted early at %d", i);
            return false;
        }
    }

    if (k_mem_alloc(256U) != NULL) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem: pool 3 did not fail when exhausted");
        return false;
    }

    k_mem_stats_t st;
    k_mem_get_stats(&st);
    if (st.pools[3].fail_count == 0U) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem: fail_count not incremented");
        return false;
    }

    for (int i = 0; i < 11; i++) {
        k_mem_free(extra[i]);
    }
    k_mem_free(p0);
    k_mem_free(p1);
    k_mem_free(p2);
    k_mem_free(p3);
    k_mem_free(NULL);

    k_mem_get_stats(&st);
    if (st.used_bytes != 0U || st.invalid_free_count != 0U || st.double_free_count != 0U) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem: leak or error after free (used=%lu)",
                 (unsigned long)st.used_bytes);
        return false;
    }

    ESP_LOGI(TAG, "[PASS] test_k_mem (4 slab pools, align, exhaustion, zero leak)");
    return true;
}

static bool test_k_mem_cjson(void)
{
    k_mem_init();
    k_mem_install_cjson_hooks();

    const char *req_json = "{\"cmd\":202,\"data\":{\"t\":\"Write Report\"}}";
    cJSON *req = cJSON_Parse(req_json);
    if (req == NULL) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem_cjson: cJSON_Parse returned NULL");
        return false;
    }

    const cJSON *cmd_item = cJSON_GetObjectItemCaseSensitive(req, "cmd");
    const cJSON *data_item = cJSON_GetObjectItemCaseSensitive(req, "data");
    const cJSON *title_item = cJSON_GetObjectItemCaseSensitive(data_item, "t");
    if (!cJSON_IsNumber(cmd_item) || cmd_item->valueint != 202 ||
        !cJSON_IsString(title_item) || strcmp(title_item->valuestring, "Write Report") != 0) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem_cjson: parsed fields mismatch");
        cJSON_Delete(req);
        return false;
    }
    cJSON_Delete(req);

    cJSON *resp = cJSON_CreateObject();
    cJSON *resp_data = cJSON_CreateObject();
    cJSON_AddNumberToObject(resp, "cmd", 202);
    cJSON_AddNumberToObject(resp, "code", 0);
    cJSON_AddNumberToObject(resp_data, "i", 2);
    cJSON_AddNumberToObject(resp_data, "id", 15);
    cJSON_AddNumberToObject(resp_data, "len", 3);
    cJSON_AddItemToObject(resp, "data", resp_data);

    char *out = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    if (out == NULL) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem_cjson: cJSON_PrintUnformatted returned NULL");
        return false;
    }

    bool match = (strcmp(out, "{\"cmd\":202,\"code\":0,\"data\":{\"i\":2,\"id\":15,\"len\":3}}") == 0);
    cJSON_free(out);
    if (!match) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem_cjson: serialized JSON mismatch");
        return false;
    }

    k_mem_stats_t st;
    k_mem_get_stats(&st);
    if (st.peak_bytes == 0U || st.used_bytes != 0U) {
        ESP_LOGE(TAG, "[FAIL] test_k_mem_cjson: stats invalid (peak=%lu used=%lu)",
                 (unsigned long)st.peak_bytes, (unsigned long)st.used_bytes);
        return false;
    }

    ESP_LOGI(TAG, "[PASS] test_k_mem_cjson (peak=%lu B, zero leak)",
             (unsigned long)st.peak_bytes);
    return true;
}

static bool test_k_ringbuf(void)
{
    k_ringbuf_t rb;
    k_ringbuf_init(&rb);

    for (uint32_t i = 0U; i < K_RINGBUF_CAPACITY; i++) {
        k_event_t evt = {
            .type = K_EVT_SELFTEST_PING,
            .timestamp_ms = i,
            .arg0 = (int32_t)i,
        };
        if (!k_ringbuf_push(&rb, &evt)) {
            ESP_LOGE(TAG, "[FAIL] test_k_ringbuf: push failed at %lu", (unsigned long)i);
            return false;
        }
    }

    k_event_t extra = {.type = K_EVT_SELFTEST_PING, .arg0 = 999};
    if (k_ringbuf_push(&rb, &extra)) {
        ESP_LOGE(TAG, "[FAIL] test_k_ringbuf: overflow push unexpectedly succeeded");
        return false;
    }

    k_ringbuf_stats_t st;
    k_ringbuf_get_stats(&rb, &st);
    if (st.overflow_count != 1U || st.count != K_RINGBUF_CAPACITY) {
        ESP_LOGE(TAG, "[FAIL] test_k_ringbuf: overflow/count mismatch");
        return false;
    }

    /* Pop 16 items and push 16 more to exercise wrap-around. */
    for (int32_t i = 0; i < 16; i++) {
        k_event_t out;
        if (!k_ringbuf_pop(&rb, &out) || out.arg0 != i) {
            ESP_LOGE(TAG, "[FAIL] test_k_ringbuf: FIFO mismatch on first pop %ld", (long)i);
            return false;
        }
    }

    for (int32_t i = 0; i < 16; i++) {
        k_event_t evt = {
            .type = K_EVT_SELFTEST_PING,
            .timestamp_ms = 100U + (uint32_t)i,
            .arg0 = 100 + i,
        };
        if (!k_ringbuf_push(&rb, &evt)) {
            ESP_LOGE(TAG, "[FAIL] test_k_ringbuf: wrap push failed at %ld", (long)i);
            return false;
        }
    }

    for (int32_t i = 16; i < 32; i++) {
        k_event_t out;
        if (!k_ringbuf_pop(&rb, &out) || out.arg0 != i) {
            ESP_LOGE(TAG, "[FAIL] test_k_ringbuf: wrap FIFO mismatch at %ld", (long)i);
            return false;
        }
    }
    for (int32_t i = 0; i < 16; i++) {
        k_event_t out;
        if (!k_ringbuf_pop(&rb, &out) || out.arg0 != (100 + i)) {
            ESP_LOGE(TAG, "[FAIL] test_k_ringbuf: wrap tail FIFO mismatch at %ld", (long)i);
            return false;
        }
    }

    if (k_ringbuf_count(&rb) != 0U) {
        ESP_LOGE(TAG, "[FAIL] test_k_ringbuf: ringbuf not empty after drain");
        return false;
    }

    ESP_LOGI(TAG, "[PASS] test_k_ringbuf (FIFO, overflow, wrap-around)");
    return true;
}

typedef struct {
    int order[4];
    int idx;
} sched_order_ctx_t;

static void selftest_low_task(void *arg)
{
    sched_order_ctx_t *ctx = (sched_order_ctx_t *)arg;
    if (ctx->idx < 4) {
        ctx->order[ctx->idx++] = 1;
    }
}

static void selftest_high_task(void *arg)
{
    sched_order_ctx_t *ctx = (sched_order_ctx_t *)arg;
    if (ctx->idx < 4) {
        ctx->order[ctx->idx++] = 2;
    }
}

static bool test_k_sched_priority(void)
{
    k_sched_init();

    sched_order_ctx_t ctx = {.idx = 0};
    k_task_id_t low_id = k_sched_add_task("st_low", selftest_low_task, &ctx, K_PRIO_LOW, 0U);
    k_task_id_t high_id = k_sched_add_task("st_high", selftest_high_task, &ctx, K_PRIO_CRITICAL, 0U);

    if (low_id == K_TASK_INVALID || high_id == K_TASK_INVALID) {
        ESP_LOGE(TAG, "[FAIL] test_k_sched_priority: add_task failed");
        k_sched_init();
        return false;
    }

    /* Signal lower-priority task first, then higher-priority task. */
    k_sched_signal_task(low_id);
    k_sched_signal_task(high_id);

    if (!k_sched_run_once() || !k_sched_run_once()) {
        ESP_LOGE(TAG, "[FAIL] test_k_sched_priority: run_once failed");
        k_sched_init();
        return false;
    }

    bool pass = (ctx.idx == 2 && ctx.order[0] == 2 && ctx.order[1] == 1);
    k_sched_init();

    if (!pass) {
        ESP_LOGE(TAG, "[FAIL] test_k_sched_priority: expected [2,1], got [%d,%d]",
                 ctx.order[0], ctx.order[1]);
        return false;
    }

    ESP_LOGI(TAG, "[PASS] test_k_sched_priority (CRITICAL preempted LOW in queue)");
    return true;
}

bool k_selftest_run_all(void)
{
    ESP_LOGI(TAG, "Running Mini-Kernel boot self-test suite...");
    bool ok = true;
    ok &= test_k_mem();
    ok &= test_k_mem_cjson();
    ok &= test_k_ringbuf();
    ok &= test_k_sched_priority();

    /* Reset memory stats after self-test so runtime profiling starts clean. */
    k_mem_init();
    k_mem_install_cjson_hooks();

    if (ok) {
        ESP_LOGI(TAG, "=== Mini-Kernel self-test: ALL 4 TESTS PASSED ===");
    } else {
        ESP_LOGE(TAG, "=== Mini-Kernel self-test: SOME TESTS FAILED ===");
    }
    return ok;
}
