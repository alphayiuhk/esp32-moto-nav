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
    bool bat_present;
    bool vbus_good;
    bool is_charging;
    bool charge_done;
    uint8_t percent;
    uint16_t bat_mv;
    uint16_t vbus_mv;
} pmu_telemetry_t;

typedef enum {
    PMU_PWR_KEY_NONE  = 0,
    PMU_PWR_KEY_SHORT = 1,
    PMU_PWR_KEY_LONG  = 2,
} pmu_pwr_key_evt_t;

/**
 * @brief Attach AXP2101 PMIC on shared I2C bus (0x34), enable fuel gauge, ADC, and safe LiPo charging.
 */
esp_err_t pmu_axp2101_init(i2c_master_bus_handle_t bus);

/**
 * @brief Read current battery percentage, voltage, VBUS, and charging state.
 */
esp_err_t pmu_axp2101_read(pmu_telemetry_t *out);

/**
 * @brief Poll and clear AXP2101 PWR key IRQ events (short press or long press).
 */
pmu_pwr_key_evt_t pmu_axp2101_poll_pwr_key(void);

/**
 * @brief Trigger clean hardware power-off via AXP2101 PMIC.
 */
void pmu_axp2101_power_off(void);

#ifdef __cplusplus
}
#endif
