#ifndef K_SELFTEST_H
#define K_SELFTEST_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Boot-time self-test suite for Mini-Kernel (k_mem, cJSON hooks, k_ringbuf, k_sched).
 */
bool k_selftest_run_all(void);

#ifdef __cplusplus
}
#endif

#endif /* K_SELFTEST_H */
