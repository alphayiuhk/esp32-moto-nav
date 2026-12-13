#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "pmu_axp2101.h"
#include "imu_qmi8658.h"

#ifdef __cplusplus
extern "C" {
#endif

#define NAV_MAX_ROUTE_PTS   32
#define NAV_MAX_BRANCHES    6
#define NAV_MAX_LANES       8
#define NAV_ROAD_MAX_LEN    64

/* Turn icon codes shared with iOS companion app */
typedef enum {
    TURN_STRAIGHT     = 0,
    TURN_LEFT         = 1,
    TURN_RIGHT        = 2,
    TURN_SLIGHT_LEFT  = 3,
    TURN_SLIGHT_RIGHT = 4,
    TURN_SHARP_LEFT   = 5,
    TURN_SHARP_RIGHT  = 6,
    TURN_UTURN        = 7,
    TURN_ROUNDABOUT   = 8,
    TURN_MERGE        = 9,
    TURN_FORK         = 10,
    TURN_ARRIVE       = 11,
} nav_turn_icon_t;

/* Lane bitmask encoding (1 byte per lane) */
#define LANE_VALID_BIT        0x80U
#define LANE_DIR_STRAIGHT     0x01U
#define LANE_DIR_LEFT         0x02U
#define LANE_DIR_RIGHT        0x04U
#define LANE_DIR_SLIGHT_LEFT  0x08U
#define LANE_DIR_SLIGHT_RIGHT 0x10U
#define LANE_DIR_UTURN        0x20U

/* BLE flags */
#define NAV_FLAG_ACTIVE       0x01U
#define NAV_FLAG_CAM_ALERT    0x02U

/* Packed BLE Characteristic Payloads (Little-Endian) */
typedef struct __attribute__((packed)) {
    uint8_t magic;            /* 0x4D ('M') */
    uint8_t flags;            /* bit0: nav_active, bit1: cam_alert */
    uint8_t turn_icon;        /* nav_turn_icon_t */
    uint8_t speed_kmh;
    uint16_t dist_m;
    uint16_t eta_min;
    int16_t heading_deg;
    uint8_t cam_limit_kmh;
    uint16_t cam_dist_m;
    uint8_t lane_count;       /* 0..8 */
    uint8_t lanes[NAV_MAX_LANES];
    uint8_t hour;
    uint8_t minute;
} ble_nav_realtime_pkt_t;

typedef struct __attribute__((packed)) {
    uint8_t point_count;      /* 0..32 */
    uint8_t branch_count;     /* 0..6 */
    int16_t pts[NAV_MAX_ROUTE_PTS][2]; /* (dx_m, dy_m) heading-up relative to rider */
    int16_t branch_bearings[NAV_MAX_BRANCHES]; /* degrees relative to rider heading */
} ble_route_geom_pkt_t;

typedef struct __attribute__((packed)) {
    uint8_t percent;
    uint16_t bat_mv;
    uint8_t flags;            /* bit0: charging, bit1: vbus_good, bit2: bat_present */
    int8_t lean_deg;
} ble_battery_status_pkt_t;

typedef struct {
    bool ble_connected;
    bool demo_mode;
    uint32_t last_ble_rx_ms;

    bool nav_active;
    bool cam_alert;
    uint8_t turn_icon;
    uint8_t speed_kmh;
    uint16_t dist_m;
    uint16_t eta_min;
    int16_t heading_deg;
    uint8_t cam_limit_kmh;
    uint16_t cam_dist_m;

    uint8_t lane_count;
    uint8_t lanes[NAV_MAX_LANES];

    uint8_t hour;
    uint8_t minute;
    float fused_heading_deg; /* 25Hz IMU yaw + GPS heading complementary fusion */
    char road_name[NAV_ROAD_MAX_LEN];

    uint8_t point_count;
    uint8_t branch_count;
    int16_t pts[NAV_MAX_ROUTE_PTS][2];
    int16_t branch_bearings[NAV_MAX_BRANCHES];

    pmu_telemetry_t pmu;
    imu_telemetry_t imu;
} nav_state_t;

#ifdef __cplusplus
}
#endif
