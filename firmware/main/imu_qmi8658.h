#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool ok;
    float lean_deg;      /* negative = left lean, positive = right lean */
    float pitch_deg;     /* forward/backward pitch tilt relative to zeroed bike frame */
    float max_left_deg;  /* positive magnitude */
    float max_right_deg; /* positive magnitude */
    float yaw_rate_dps;  /* world-vertical projected CW turn rate (deg/s) */
    float est_g[3];      /* estimated world-up unit vector in sensor body frame */
    bool is_moving;
} imu_telemetry_t;

esp_err_t imu_qmi8658_init(i2c_master_bus_handle_t bus);
esp_err_t imu_qmi8658_update(imu_telemetry_t *out, float dt_sec, float gps_speed_kmh);
void imu_qmi8658_reset_max(void);
void imu_qmi8658_zero_lean(void);

#ifdef __cplusplus
}
#endif
