#ifndef BLE_SERVICE_H
#define BLE_SERVICE_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * NimBLE GATT Server BSP Layer (ESP32-C6)
 * Implements docs/spec.md v1.2 Service (...5600) with RPC (...5601) and Status (...5602).
 * Inbound RPC payloads are allocated from k_mem and dispatched into Mini-Kernel events.
 */

bool ble_service_init(void);
bool ble_service_is_connected(void);

bool ble_service_notify_rpc(const char *json, size_t len);
void ble_service_set_status_json(const char *json, size_t len);
bool ble_service_notify_status(const char *json, size_t len);

#ifdef __cplusplus
}
#endif

#endif /* BLE_SERVICE_H */
