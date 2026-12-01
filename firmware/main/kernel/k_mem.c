#include "k_mem.h"

#include <inttypes.h>
#include <stdbool.h>
#include <string.h>

#include "cJSON.h"
#include "esp_log.h"
#include "k_port.h"

static const char *TAG = "k_mem";

#define K_MEM_MAGIC 0xA55AU

#define POOL0_BLOCK_SIZE 32U
#define POOL0_COUNT      48U

#define POOL1_BLOCK_SIZE 64U
#define POOL1_COUNT      48U

#define POOL2_BLOCK_SIZE 128U
#define POOL2_COUNT      24U

#define POOL3_BLOCK_SIZE 256U
#define POOL3_COUNT      12U

typedef struct {
    uint16_t magic;
    uint8_t pool_idx;
    uint8_t in_use;
    uint32_t req_size;
} k_mem_block_hdr_t;

_Static_assert(sizeof(k_mem_block_hdr_t) == 8U, "Header must stay 8-byte aligned");

typedef struct k_mem_free_node {
    struct k_mem_free_node *next;
} k_mem_free_node_t;

#define POOL0_SLOT_SIZE (sizeof(k_mem_block_hdr_t) + POOL0_BLOCK_SIZE)
#define POOL1_SLOT_SIZE (sizeof(k_mem_block_hdr_t) + POOL1_BLOCK_SIZE)
#define POOL2_SLOT_SIZE (sizeof(k_mem_block_hdr_t) + POOL2_BLOCK_SIZE)
#define POOL3_SLOT_SIZE (sizeof(k_mem_block_hdr_t) + POOL3_BLOCK_SIZE)

static uint8_t s_pool0_buf[POOL0_COUNT * POOL0_SLOT_SIZE] __attribute__((aligned(8)));
static uint8_t s_pool1_buf[POOL1_COUNT * POOL1_SLOT_SIZE] __attribute__((aligned(8)));
static uint8_t s_pool2_buf[POOL2_COUNT * POOL2_SLOT_SIZE] __attribute__((aligned(8)));
static uint8_t s_pool3_buf[POOL3_COUNT * POOL3_SLOT_SIZE] __attribute__((aligned(8)));

typedef struct {
    uint8_t *base;
    size_t block_size;
    size_t slot_size;
    uint16_t total_blocks;
    k_mem_free_node_t *free_head;
    uint16_t used_blocks;
    uint16_t peak_blocks;
    uint32_t alloc_count;
    uint32_t free_count;
    uint32_t fail_count;
} k_mem_pool_t;

static k_mem_pool_t s_pools[K_MEM_NUM_POOLS];
static uint32_t s_total_bytes = 0U;
static uint32_t s_used_bytes = 0U;
static uint32_t s_peak_bytes = 0U;
static uint32_t s_invalid_free_count = 0U;
static uint32_t s_double_free_count = 0U;

static void init_pool(uint8_t idx, uint8_t *base, size_t block_size, uint16_t count)
{
    k_mem_pool_t *p = &s_pools[idx];
    size_t slot_size = sizeof(k_mem_block_hdr_t) + block_size;

    p->base = base;
    p->block_size = block_size;
    p->slot_size = slot_size;
    p->total_blocks = count;
    p->free_head = NULL;
    p->used_blocks = 0U;
    p->peak_blocks = 0U;
    p->alloc_count = 0U;
    p->free_count = 0U;
    p->fail_count = 0U;

    memset(base, 0, (size_t)count * slot_size);

    /* Link blocks in reverse so index 0 sits at the head of the free list. */
    for (int32_t i = (int32_t)count - 1; i >= 0; i--) {
        uint8_t *slot = base + ((size_t)i * slot_size);
        k_mem_block_hdr_t *hdr = (k_mem_block_hdr_t *)slot;
        hdr->magic = K_MEM_MAGIC;
        hdr->pool_idx = idx;
        hdr->in_use = 0U;
        hdr->req_size = 0U;

        k_mem_free_node_t *node = (k_mem_free_node_t *)(slot + sizeof(k_mem_block_hdr_t));
        node->next = p->free_head;
        p->free_head = node;
    }
}

void k_mem_init(void)
{
    k_port_enter_critical();
    init_pool(0U, s_pool0_buf, POOL0_BLOCK_SIZE, POOL0_COUNT);
    init_pool(1U, s_pool1_buf, POOL1_BLOCK_SIZE, POOL1_COUNT);
    init_pool(2U, s_pool2_buf, POOL2_BLOCK_SIZE, POOL2_COUNT);
    init_pool(3U, s_pool3_buf, POOL3_BLOCK_SIZE, POOL3_COUNT);

    s_total_bytes = (POOL0_BLOCK_SIZE * POOL0_COUNT) +
                    (POOL1_BLOCK_SIZE * POOL1_COUNT) +
                    (POOL2_BLOCK_SIZE * POOL2_COUNT) +
                    (POOL3_BLOCK_SIZE * POOL3_COUNT);
    s_used_bytes = 0U;
    s_peak_bytes = 0U;
    s_invalid_free_count = 0U;
    s_double_free_count = 0U;
    k_port_exit_critical();
}

void *k_mem_alloc(size_t size)
{
    if (size == 0U) {
        size = 1U;
    }

    void *result = NULL;
    int8_t matched_pool = -1;
    bool exhausted = false;

    k_port_enter_critical();
    for (uint8_t i = 0U; i < K_MEM_NUM_POOLS; i++) {
        if (size <= s_pools[i].block_size) {
            matched_pool = (int8_t)i;
            k_mem_pool_t *p = &s_pools[i];
            if (p->free_head != NULL) {
                k_mem_free_node_t *node = p->free_head;
                p->free_head = node->next;

                uint8_t *payload = (uint8_t *)node;
                k_mem_block_hdr_t *hdr = (k_mem_block_hdr_t *)(payload - sizeof(k_mem_block_hdr_t));
                hdr->magic = K_MEM_MAGIC;
                hdr->pool_idx = i;
                hdr->in_use = 1U;
                hdr->req_size = (uint32_t)size;

                p->used_blocks++;
                if (p->used_blocks > p->peak_blocks) {
                    p->peak_blocks = p->used_blocks;
                }
                p->alloc_count++;

                s_used_bytes += (uint32_t)p->block_size;
                if (s_used_bytes > s_peak_bytes) {
                    s_peak_bytes = s_used_bytes;
                }
                result = payload;
            } else {
                p->fail_count++;
                exhausted = true;
            }
            break;
        }
    }
    k_port_exit_critical();

    if (matched_pool < 0) {
        ESP_LOGE(TAG, "Allocation size %u exceeds max pool block (%u)",
                 (unsigned)size, (unsigned)POOL3_BLOCK_SIZE);
    } else if (exhausted) {
        ESP_LOGW(TAG, "Pool %d (%u B) exhausted for req=%u",
                 matched_pool, (unsigned)s_pools[matched_pool].block_size, (unsigned)size);
    }

    return result;
}

void *k_mem_calloc(size_t count, size_t size)
{
    if (count != 0U && size > (SIZE_MAX / count)) {
        return NULL;
    }
    size_t total = count * size;
    void *ptr = k_mem_alloc(total);
    if (ptr != NULL && total > 0U) {
        memset(ptr, 0, total);
    }
    return ptr;
}

void k_mem_free(void *ptr)
{
    if (ptr == NULL) {
        return;
    }

    uintptr_t payload_addr = (uintptr_t)ptr;
    if (payload_addr < sizeof(k_mem_block_hdr_t)) {
        k_port_enter_critical();
        s_invalid_free_count++;
        k_port_exit_critical();
        ESP_LOGE(TAG, "Invalid free pointer %p", ptr);
        return;
    }

    uintptr_t hdr_addr = payload_addr - sizeof(k_mem_block_hdr_t);
    int8_t pool_idx = -1;

    for (uint8_t i = 0U; i < K_MEM_NUM_POOLS; i++) {
        uintptr_t base = (uintptr_t)s_pools[i].base;
        uintptr_t end = base + ((size_t)s_pools[i].total_blocks * s_pools[i].slot_size);
        if (hdr_addr >= base && hdr_addr < end) {
            if (((hdr_addr - base) % s_pools[i].slot_size) == 0U) {
                pool_idx = (int8_t)i;
            }
            break;
        }
    }

    if (pool_idx < 0) {
        k_port_enter_critical();
        s_invalid_free_count++;
        k_port_exit_critical();
        ESP_LOGE(TAG, "Pointer %p does not belong to any k_mem pool", ptr);
        return;
    }

    bool bad_magic = false;
    bool double_free = false;

    k_port_enter_critical();
    k_mem_pool_t *p = &s_pools[pool_idx];
    k_mem_block_hdr_t *hdr = (k_mem_block_hdr_t *)hdr_addr;

    if (hdr->magic != K_MEM_MAGIC || hdr->pool_idx != (uint8_t)pool_idx) {
        s_invalid_free_count++;
        bad_magic = true;
    } else if (hdr->in_use == 0U) {
        s_double_free_count++;
        double_free = true;
    } else {
        hdr->in_use = 0U;
        hdr->req_size = 0U;

        k_mem_free_node_t *node = (k_mem_free_node_t *)ptr;
        node->next = p->free_head;
        p->free_head = node;

        if (p->used_blocks > 0U) {
            p->used_blocks--;
        }
        p->free_count++;
        if (s_used_bytes >= (uint32_t)p->block_size) {
            s_used_bytes -= (uint32_t)p->block_size;
        } else {
            s_used_bytes = 0U;
        }
    }
    k_port_exit_critical();

    if (bad_magic) {
        ESP_LOGE(TAG, "Corrupted block header at %p", ptr);
    } else if (double_free) {
        ESP_LOGE(TAG, "Double free detected at %p (pool %d)", ptr, pool_idx);
    }
}

void k_mem_install_cjson_hooks(void)
{
    cJSON_Hooks hooks = {
        .malloc_fn = k_mem_alloc,
        .free_fn = k_mem_free,
    };
    cJSON_InitHooks(&hooks);
    ESP_LOGI(TAG, "cJSON hooks bound to k_mem static slab pools");
}

void k_mem_get_stats(k_mem_stats_t *out)
{
    if (out == NULL) {
        return;
    }

    k_port_enter_critical();
    for (uint8_t i = 0U; i < K_MEM_NUM_POOLS; i++) {
        out->pools[i].block_size = (uint16_t)s_pools[i].block_size;
        out->pools[i].total_blocks = s_pools[i].total_blocks;
        out->pools[i].used_blocks = s_pools[i].used_blocks;
        out->pools[i].peak_blocks = s_pools[i].peak_blocks;
        out->pools[i].alloc_count = s_pools[i].alloc_count;
        out->pools[i].free_count = s_pools[i].free_count;
        out->pools[i].fail_count = s_pools[i].fail_count;
    }
    out->total_bytes = s_total_bytes;
    out->used_bytes = s_used_bytes;
    out->peak_bytes = s_peak_bytes;
    out->invalid_free_count = s_invalid_free_count;
    out->double_free_count = s_double_free_count;
    k_port_exit_critical();
}

void k_mem_dump_stats(void)
{
    k_mem_stats_t st;
    k_mem_get_stats(&st);

    ESP_LOGI(TAG, "=== k_mem Slab Pools (used=%" PRIu32 "/%" PRIu32 " B, peak=%" PRIu32 " B, inv=%" PRIu32 ", dbl=%" PRIu32 ") ===",
             st.used_bytes, st.total_bytes, st.peak_bytes,
             st.invalid_free_count, st.double_free_count);
    for (uint8_t i = 0U; i < K_MEM_NUM_POOLS; i++) {
        const k_mem_pool_stats_t *p = &st.pools[i];
        ESP_LOGI(TAG, "  Pool[%u] %3uB: used=%2u/%2u peak=%2u alloc=%" PRIu32 " free=%" PRIu32 " fail=%" PRIu32,
                 i, p->block_size, p->used_blocks, p->total_blocks,
                 p->peak_blocks, p->alloc_count, p->free_count, p->fail_count);
    }
}
