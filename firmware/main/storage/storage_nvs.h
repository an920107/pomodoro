#ifndef STORAGE_NVS_H
#define STORAGE_NVS_H

#include <stdbool.h>

#include "protocol.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * NVS Persistence Layer (namespace: "pomodoro")
 * Stores versioned binary blobs for config, To-Do list, and unsynced history.
 */

bool storage_nvs_load_config(pomodoro_config_t *out_cfg);
bool storage_nvs_save_config(const pomodoro_config_t *cfg);

bool storage_nvs_load_todos(void);
bool storage_nvs_save_todos(void);

bool storage_nvs_load_history(void);
bool storage_nvs_save_history(void);

#ifdef __cplusplus
}
#endif

#endif /* STORAGE_NVS_H */
