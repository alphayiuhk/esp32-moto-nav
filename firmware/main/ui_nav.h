#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "nav_state.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    UI_PAGE_NAV = 0,
    UI_PAGE_TELEMETRY = 1,
} ui_page_t;

typedef enum {
    UI_ACTION_NONE = 0,
    UI_ACTION_CYCLE_BRIGHTNESS,
    UI_ACTION_CYCLE_ZOOM,
    UI_ACTION_TOGGLE_PAGE,
    UI_ACTION_RESET_MAX_LEAN,
    UI_ACTION_ZERO_IMU,
    UI_ACTION_TOGGLE_THEME,
    UI_ACTION_POWER_OFF,
} ui_action_t;

/**
 * @brief Notify UI that IMU zeroing occurred so it shows a brief confirmation.
 */
void ui_nav_notify_zeroed(void);

/**
 * @brief Build all LVGL v9 screens/widgets (must be called under bsp_display_lock).
 */
void ui_nav_init(void);

/**
 * @brief Refresh UI from current navigation + battery + IMU snapshot (under bsp_display_lock).
 */
void ui_nav_update(const nav_state_t *st, uint8_t brightness_pct, bool touch_locked, bool light_mode);

/**
 * @brief Switch active page (NAV <-> TELEMETRY).
 */
void ui_nav_set_page(ui_page_t page);
ui_page_t ui_nav_get_page(void);

/**
 * @brief Cycle map zoom scale (100m -> 200m -> 500m).
 */
void ui_nav_cycle_zoom(void);

/**
 * @brief Pop any pending user touch action (thread-safe).
 */
ui_action_t ui_nav_pop_action(void);

#ifdef __cplusplus
}
#endif
