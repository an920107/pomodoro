#ifndef SENSOR_VL53_H
#define SENSOR_VL53_H

#include <stdbool.h>
#include <stdint.h>

#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * I2C Time-of-Flight Distance Sensor Driver (Auto-detect VL53L0X / VL53L1X)
 * Uses ESP-IDF v5 i2c_master API with non-blocking polling in Mini-Kernel.
 */

typedef enum {
    VL53_MODEL_NONE = 0,
    VL53_MODEL_L0X = 1,
    VL53_MODEL_L1X = 2,
} vl53_model_t;

bool sensor_vl53_init(void);
vl53_model_t sensor_vl53_get_model(void);
const char *sensor_vl53_model_name(void);

bool sensor_vl53_read_cm(uint16_t *out_cm);
i2c_master_bus_handle_t sensor_vl53_get_i2c_bus(void);

#ifdef __cplusplus
}
#endif

#endif /* SENSOR_VL53_H */
