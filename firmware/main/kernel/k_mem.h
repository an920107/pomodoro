#ifndef K_MEM_H
#define K_MEM_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Static Fixed-Block Slab Memory Pool Allocator
 * Eliminates dynamic heap fragmentation and tracks watermark & leak stats.
 */

#define K_MEM_NUM_POOLS 4U

typedef struct {
    uint16_t block_size;
    uint16_t total_blocks;
    uint16_t used_blocks;
    uint16_t peak_blocks;
    uint32_t alloc_count;
    uint32_t free_count;
    uint32_t fail_count;
} k_mem_pool_stats_t;

typedef struct {
    k_mem_pool_stats_t pools[K_MEM_NUM_POOLS];
    uint32_t total_bytes;
    uint32_t used_bytes;
    uint32_t peak_bytes;
    uint32_t invalid_free_count;
    uint32_t double_free_count;
} k_mem_stats_t;

void k_mem_init(void);
void *k_mem_alloc(size_t size);
void *k_mem_calloc(size_t count, size_t size);
void k_mem_free(void *ptr);

void k_mem_install_cjson_hooks(void);

void k_mem_get_stats(k_mem_stats_t *out);
void k_mem_dump_stats(void);

#ifdef __cplusplus
}
#endif

#endif /* K_MEM_H */
