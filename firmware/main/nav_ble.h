#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "nav_state.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Initialize shared navigation state mutex and NimBLE GATT server ("MotoNav-S3").
 */
esp_err_t nav_ble_init(void);

/**
 * @brief Copy current navigation + sensor snapshot for UI rendering.
 */
void nav_state_get_snapshot(nav_state_t *out);

/**
 * @brief Update PMU, IMU, and 25Hz heading fusion inside shared navigation state and notify iPhone if subscribed.
 */
void nav_state_update_sensors(const pmu_telemetry_t *pmu, const imu_telemetry_t *imu, float dt_sec);

/**
 * @brief Advance built-in HK motorcycle demo sequence when iPhone is not connected.
 */
void nav_demo_tick(uint32_t now_ms);

#ifdef __cplusplus
}
#endif
