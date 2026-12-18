#include <stdio.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#include "bsp/esp32_s3_touch_lcd_1_83.h"
#include "bsp/display.h"

#include "pmu_axp2101.h"
#include "imu_qmi8658.h"
#include "nav_ble.h"
#include "ui_nav.h"

#define BOOT_BTN_GPIO           GPIO_NUM_0
#define AUTO_DIM_IDLE_MS        180000U
#define LOW_BATT_SHUTDOWN_PCT   3U

static const char *TAG = "moto_nav";

static const uint8_t s_bri_levels[3] = {100, 55, 25};
static uint8_t s_bri_idx = 0;
static bool s_auto_dimmed = false;
static bool s_touch_locked = false;
static bool s_light_mode = true; /* Default Daylight Light Mode for sun readability */

static void nvs_load_theme(void)
{
    nvs_handle_t h;
    if (nvs_open("motonav", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    uint8_t v = 1;
    if (nvs_get_u8(h, "light_mode", &v) == ESP_OK) {
        s_light_mode = (v != 0);
    }
    nvs_close(h);
}

static void nvs_save_theme(void)
{
    nvs_handle_t h;
    if (nvs_open("motonav", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_u8(h, "light_mode", s_light_mode ? 1 : 0);
    nvs_commit(h);
    nvs_close(h);
}

static void boot_button_init(void)
{
    gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << BOOT_BTN_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&cfg);
}

static void apply_brightness(uint8_t pct)
{
    bsp_display_brightness_set(pct);
}

static void cycle_brightness(void)
{
    s_bri_idx = (uint8_t)((s_bri_idx + 1) % 3);
    s_auto_dimmed = false;
    apply_brightness(s_bri_levels[s_bri_idx]);
    ESP_LOGI(TAG, "Brightness set to %u%%", s_bri_levels[s_bri_idx]);
}

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    nvs_load_theme();
    boot_button_init();

    /* Initialize display, CST816S touch, shared I2C bus, and LVGL v9 port */
    lv_display_t *disp = bsp_display_start();
    if (!disp) {
        ESP_LOGE(TAG, "bsp_display_start failed");
        return;
    }
    apply_brightness(s_bri_levels[s_bri_idx]);

    /* Attach AXP2101 PMU & QMI8658 IMU onto the BSP's existing I2C master bus */
    i2c_master_bus_handle_t i2c_bus = bsp_i2c_get_handle();
    if (pmu_axp2101_init(i2c_bus) != ESP_OK) {
        ESP_LOGW(TAG, "AXP2101 init warning (continuing)");
    }
    if (imu_qmi8658_init(i2c_bus) != ESP_OK) {
        ESP_LOGW(TAG, "QMI8658 init warning (continuing)");
    }

    ESP_ERROR_CHECK(nav_ble_init());

    bsp_display_lock(0);
    ui_nav_init();
    bsp_display_unlock();

    ESP_LOGI(TAG, "MotoNav-S3 started");

    pmu_telemetry_t pmu = {0};
    imu_telemetry_t imu = {0};
    nav_state_t snap = {0};

    uint32_t last_activity_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    uint32_t last_imu_ms = last_activity_ms;
    uint32_t last_pmu_ms = 0;
    uint32_t last_ui_ms = 0;
    uint32_t last_log_ms = 0;
    uint32_t boot_press_start_ms = 0;
    bool boot_was_down = false;
    bool boot_long_handled = false;

    for (;;) {
        uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);

        /* 1. BOOT button (GPIO0): short=page toggle, 1.5s long=touch-lock toggle */
        bool boot_down = (gpio_get_level(BOOT_BTN_GPIO) == 0);
        if (boot_down && !boot_was_down) {
            boot_press_start_ms = now_ms;
            boot_long_handled = false;
            last_activity_ms = now_ms;
        } else if (boot_down && !boot_long_handled && (now_ms - boot_press_start_ms >= 1500)) {
            s_touch_locked = !s_touch_locked;
            boot_long_handled = true;
            ESP_LOGI(TAG, "Ride touch-lock: %s", s_touch_locked ? "ON" : "OFF");
        } else if (!boot_down && boot_was_down) {
            if (!boot_long_handled) {
                bsp_display_lock(0);
                ui_page_t next = (ui_nav_get_page() == UI_PAGE_NAV)
                                 ? UI_PAGE_TELEMETRY : UI_PAGE_NAV;
                ui_nav_set_page(next);
                bsp_display_unlock();
            }
        }
        boot_was_down = boot_down;

        /* 2. AXP2101 PWR key: short press -> cycle brightness, 2s long press -> power off */
        pmu_pwr_key_evt_t pwr_evt = pmu_axp2101_poll_pwr_key();
        if (pwr_evt == PMU_PWR_KEY_LONG) {
            ESP_LOGW(TAG, "PWR key long press -> power off");
            apply_brightness(0);
            vTaskDelay(pdMS_TO_TICKS(100));
            pmu_axp2101_power_off();
        } else if (pwr_evt == PMU_PWR_KEY_SHORT) {
            last_activity_ms = now_ms;
            cycle_brightness();
        }

        /* 3. Process touch UI actions */
        ui_action_t act = ui_nav_pop_action();
        if (act != UI_ACTION_NONE) {
            last_activity_ms = now_ms;
            if (act == UI_ACTION_CYCLE_BRIGHTNESS) {
                cycle_brightness();
            } else if (act == UI_ACTION_CYCLE_ZOOM) {
                bsp_display_lock(0);
                ui_nav_cycle_zoom();
                bsp_display_unlock();
            } else if (act == UI_ACTION_TOGGLE_PAGE) {
                bsp_display_lock(0);
                ui_page_t next = (ui_nav_get_page() == UI_PAGE_NAV)
                                 ? UI_PAGE_TELEMETRY : UI_PAGE_NAV;
                ui_nav_set_page(next);
                bsp_display_unlock();
            } else if (act == UI_ACTION_RESET_MAX_LEAN) {
                imu_qmi8658_reset_max();
            } else if (act == UI_ACTION_ZERO_IMU) {
                imu_qmi8658_zero_lean();
                bsp_display_lock(0);
                ui_nav_notify_zeroed();
                bsp_display_unlock();
            } else if (act == UI_ACTION_TOGGLE_THEME) {
                s_light_mode = !s_light_mode;
                nvs_save_theme();
                ESP_LOGI(TAG, "Theme switched to %s", s_light_mode ? "LIGHT (day)" : "DARK (night)");
            } else if (act == UI_ACTION_POWER_OFF) {
                pmu_axp2101_power_off();
            }
        }

        /* 4. Update IMU & 50Hz 6-DOF AHRS + heading fusion */
        if (now_ms - last_imu_ms >= 20) {
            float dt = (float)(now_ms - last_imu_ms) / 1000.0f;
            last_imu_ms = now_ms;
            nav_state_get_snapshot(&snap);
            float gps_spd = (snap.ble_connected && !snap.demo_mode) ? (float)snap.speed_kmh : 0.0f;
            if (imu_qmi8658_update(&imu, dt, gps_spd) == ESP_OK && imu.is_moving) {
                last_activity_ms = now_ms;
                if (s_auto_dimmed) {
                    s_auto_dimmed = false;
                    apply_brightness(s_bri_levels[s_bri_idx]);
                    ESP_LOGI(TAG, "Motion wake: brightness restored");
                }
            }
            nav_state_update_sensors(&pmu, &imu, dt);
        } else {
            nav_state_update_sensors(&pmu, NULL, 0.0f);
        }

        /* 5. Update AXP2101 Battery PMU at 1Hz */
        if (now_ms - last_pmu_ms >= 1000) {
            last_pmu_ms = now_ms;
            pmu_axp2101_read(&pmu);
            if (pmu.ok && pmu.bat_present && !pmu.vbus_good && pmu.percent <= LOW_BATT_SHUTDOWN_PCT) {
                ESP_LOGW(TAG, "Critical battery (%u%%, %umV) -> power off", pmu.percent, pmu.bat_mv);
                vTaskDelay(pdMS_TO_TICKS(500));
                pmu_axp2101_power_off();
            }
        }

        /* 6. Auto-dim when parked & idle on battery */
        if (!s_auto_dimmed && (now_ms - last_activity_ms >= AUTO_DIM_IDLE_MS)) {
            s_auto_dimmed = true;
            apply_brightness(15);
            ESP_LOGI(TAG, "Parked idle: auto-dim to 15%%");
        }

        /* 7. Advance built-in HK demo when disconnected */
        nav_demo_tick(now_ms);

        /* 8. Refresh LVGL UI at 20Hz for smooth IMU map rotation & SC77 tilt */
        if (now_ms - last_ui_ms >= 50) {
            last_ui_ms = now_ms;
            nav_state_get_snapshot(&snap);
            if (bsp_display_lock(30)) {
                uint8_t cur_bri = s_auto_dimmed ? 15 : s_bri_levels[s_bri_idx];
                ui_nav_update(&snap, cur_bri, s_touch_locked, s_light_mode);
                bsp_display_unlock();
            }
        }

        /* 9. Periodic ASCII telemetry log every 5s */
        if (now_ms - last_log_ms >= 5000) {
            last_log_ms = now_ms;
            ESP_LOGI(TAG, "bat=%u%% (%umV chg=%d vbus=%d) lean=%.1f pitch=%.1f yaw=%.1f g=[%.2f,%.2f,%.2f] ble=%d",
                     pmu.percent, pmu.bat_mv, pmu.is_charging, pmu.vbus_good,
                     imu.lean_deg, imu.pitch_deg, imu.yaw_rate_dps,
                     imu.est_g[0], imu.est_g[1], imu.est_g[2], snap.ble_connected);
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }
}
