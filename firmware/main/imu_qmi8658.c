#include "imu_qmi8658.h"

#include <math.h>
#include <string.h>
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"

#define QMI8658_REG_WHO_AM_I 0x00
#define QMI8658_REG_CTRL1    0x02
#define QMI8658_REG_CTRL2    0x03
#define QMI8658_REG_CTRL3    0x04
#define QMI8658_REG_CTRL5    0x06
#define QMI8658_REG_CTRL7    0x08
#define QMI8658_REG_AX_L     0x35

#define NVS_NS_MOTONAV       "motonav"
#define NVS_KEY_G0X          "g0x2"
#define NVS_KEY_G0Y          "g0y2"
#define NVS_KEY_G0Z          "g0z2"
#define NVS_KEY_MAX_L        "max_l"
#define NVS_KEY_MAX_R        "max_r"

#define DEG2RAD              ((float)M_PI / 180.0f)
#define RAD2DEG              (180.0f / (float)M_PI)
#define LEAN_SUSTAIN_SAMPLES 12

static const char *TAG = "imu_qmi8658";
static i2c_master_dev_handle_t s_dev = NULL;
static bool s_ready = false;

/* Motorcycle vibration de-noise stages (median-3 -> IIR LPF -> slew/deadband -> sustained max) */
static bool s_med_init = false;
static uint8_t s_med_idx = 0;
static float s_acc_hist[3][3];
static float s_gyr_hist[3][3];
static float s_acc_lpf[3] = {1.0f, 0.0f, 0.0f};
static float s_gyr_lpf[3] = {0.0f, 0.0f, 0.0f};
static float s_lean_filt = 0.0f;
static float s_lean_win[LEAN_SUSTAIN_SAMPLES];
static uint8_t s_lean_win_idx = 0;
static uint8_t s_lean_win_cnt = 0;

/* 6-DOF Mahony Quaternion AHRS state (Body -> World) */
static float s_q[4] = {1.0f, 0.0f, 0.0f, 0.0f};
static bool s_ahrs_init = false;
static float s_err_int[3] = {0.0f, 0.0f, 0.0f};
static float s_gyro_bias[3] = {0.0f, 0.0f, 0.0f};
static float s_est_g[3] = {1.0f, 0.0f, 0.0f};

/* Zeroed 3D bike frame in Body coords (Waveshare 1.83": +X=top, +Y=left/lean, +Z=out-of-screen) */
static float s_zero_g[3] = {1.0f, 0.0f, 0.0f};
static float s_u0[3] = {1.0f, 0.0f, 0.0f};
static float s_l0[3] = {0.0f, 1.0f, 0.0f};
static float s_f0[3] = {0.0f, 0.0f, 1.0f};

static float s_lean_deg = 0.0f;
static float s_pitch_deg = 0.0f;
static float s_max_left = 0.0f;
static float s_max_right = 0.0f;
static float s_saved_max_l = 0.0f;
static float s_saved_max_r = 0.0f;
static uint32_t s_last_nvs_save_ms = 0;

static float median3f(float a, float b, float c)
{
    if (a > b) { float t = a; a = b; b = t; }
    if (b > c) { float t = b; b = c; c = t; }
    if (a > b) { b = a; }
    return b;
}

static bool normalize3(float v[3])
{
    float n = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    if (n < 1e-6f) {
        return false;
    }
    v[0] /= n;
    v[1] /= n;
    v[2] /= n;
    return true;
}

static void rebuild_zero_basis(void)
{
    if (!normalize3(s_zero_g)) {
        s_zero_g[0] = 1.0f;
        s_zero_g[1] = 0.0f;
        s_zero_g[2] = 0.0f;
    }
    s_u0[0] = s_zero_g[0];
    s_u0[1] = s_zero_g[1];
    s_u0[2] = s_zero_g[2];

    /* Project sensor +Y (screen left, opposite USB-C port) orthogonal to s_u0 for lateral lean */
    float lx = -s_u0[1] * s_u0[0];
    float ly = 1.0f - s_u0[1] * s_u0[1];
    float lz = -s_u0[1] * s_u0[2];
    float ln = sqrtf(lx * lx + ly * ly + lz * lz);
    if (ln < 0.1f) {
        lx = 1.0f - s_u0[0] * s_u0[0];
        ly = -s_u0[0] * s_u0[1];
        lz = -s_u0[0] * s_u0[2];
        ln = sqrtf(lx * lx + ly * ly + lz * lz);
    }
    if (ln > 1e-6f) {
        s_l0[0] = lx / ln;
        s_l0[1] = ly / ln;
        s_l0[2] = lz / ln;
    } else {
        s_l0[0] = 0.0f;
        s_l0[1] = 1.0f;
        s_l0[2] = 0.0f;
    }

    /* f0 = u0 x l0 */
    s_f0[0] = s_u0[1] * s_l0[2] - s_u0[2] * s_l0[1];
    s_f0[1] = s_u0[2] * s_l0[0] - s_u0[0] * s_l0[2];
    s_f0[2] = s_u0[0] * s_l0[1] - s_u0[1] * s_l0[0];
    normalize3(s_f0);
}

static void nvs_load_state(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS_MOTONAV, NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    int32_t gx_i = 0, gy_i = 0, gz_i = 0;
    if (nvs_get_i32(h, NVS_KEY_G0X, &gx_i) == ESP_OK &&
        nvs_get_i32(h, NVS_KEY_G0Y, &gy_i) == ESP_OK &&
        nvs_get_i32(h, NVS_KEY_G0Z, &gz_i) == ESP_OK) {
        float g0x = (float)gx_i / 10000.0f;
        float g0y = (float)gy_i / 10000.0f;
        float g0z = (float)gz_i / 10000.0f;
        float norm = sqrtf(g0x * g0x + g0y * g0y + g0z * g0z);
        if (norm >= 0.8f && norm <= 1.2f) {
            s_zero_g[0] = g0x / norm;
            s_zero_g[1] = g0y / norm;
            s_zero_g[2] = g0z / norm;
        }
    }
    int32_t val = 0;
    if (nvs_get_i32(h, NVS_KEY_MAX_L, &val) == ESP_OK && val >= 0 && val <= 600) {
        s_max_left = (float)val / 10.0f;
    }
    if (nvs_get_i32(h, NVS_KEY_MAX_R, &val) == ESP_OK && val >= 0 && val <= 600) {
        s_max_right = (float)val / 10.0f;
    }
    nvs_close(h);
    s_saved_max_l = s_max_left;
    s_saved_max_r = s_max_right;
}

static void nvs_save_max(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS_MOTONAV, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, NVS_KEY_MAX_L, (int32_t)lroundf(s_max_left * 10.0f));
    nvs_set_i32(h, NVS_KEY_MAX_R, (int32_t)lroundf(s_max_right * 10.0f));
    nvs_commit(h);
    nvs_close(h);
    s_saved_max_l = s_max_left;
    s_saved_max_r = s_max_right;
}

static void nvs_save_zero(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS_MOTONAV, NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    nvs_set_i32(h, NVS_KEY_G0X, (int32_t)lroundf(s_zero_g[0] * 10000.0f));
    nvs_set_i32(h, NVS_KEY_G0Y, (int32_t)lroundf(s_zero_g[1] * 10000.0f));
    nvs_set_i32(h, NVS_KEY_G0Z, (int32_t)lroundf(s_zero_g[2] * 10000.0f));
    nvs_commit(h);
    nvs_close(h);
}

static esp_err_t read_bytes(uint8_t reg, uint8_t *buf, size_t len)
{
    if (!s_dev) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2c_master_transmit_receive(s_dev, &reg, 1, buf, len, 50);
}

static esp_err_t write_reg(uint8_t reg, uint8_t val)
{
    if (!s_dev) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), 50);
}

esp_err_t imu_qmi8658_init(i2c_master_bus_handle_t bus)
{
    if (!bus) {
        return ESP_ERR_INVALID_ARG;
    }

    const uint8_t addrs[2] = {0x6B, 0x6A};
    uint8_t found_addr = 0;

    for (int i = 0; i < 2; i++) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = addrs[i],
            .scl_speed_hz = 400000,
        };
        i2c_master_dev_handle_t cand = NULL;
        if (i2c_master_bus_add_device(bus, &dev_cfg, &cand) != ESP_OK) {
            continue;
        }
        uint8_t reg = QMI8658_REG_WHO_AM_I;
        uint8_t who = 0;
        if (i2c_master_transmit_receive(cand, &reg, 1, &who, 1, 50) == ESP_OK && who == 0x05) {
            s_dev = cand;
            found_addr = addrs[i];
            break;
        }
        i2c_master_bus_rm_device(cand);
    }

    if (!s_dev) {
        ESP_LOGW(TAG, "QMI8658 not found at 0x6B/0x6A");
        s_ready = false;
        return ESP_ERR_NOT_FOUND;
    }

    /* CTRL1: enable address auto-increment (0x40) */
    write_reg(QMI8658_REG_CTRL1, 0x40);
    /* CTRL2: +/-4g (aFS=001 -> 0x10) + ~250Hz ODR (0x05) */
    write_reg(QMI8658_REG_CTRL2, 0x15);
    /* CTRL3: +/-512dps (gFS=101 -> 0x50) + ~250Hz ODR (0x05) */
    write_reg(QMI8658_REG_CTRL3, 0x55);
    /* CTRL5: enable on-chip Accel + Gyro LPF_MODE_0 (2.66% of 250Hz ODR ~= 6.65Hz) */
    write_reg(QMI8658_REG_CTRL5, 0x11);
    /* CTRL7: enable accel + gyro */
    write_reg(QMI8658_REG_CTRL7, 0x03);

    s_ready = true;
    s_ahrs_init = false;
    s_med_init = false;
    s_med_idx = 0;
    memset(s_acc_hist, 0, sizeof(s_acc_hist));
    memset(s_gyr_hist, 0, sizeof(s_gyr_hist));
    s_acc_lpf[0] = 1.0f; s_acc_lpf[1] = 0.0f; s_acc_lpf[2] = 0.0f;
    s_gyr_lpf[0] = 0.0f; s_gyr_lpf[1] = 0.0f; s_gyr_lpf[2] = 0.0f;
    s_lean_filt = 0.0f;
    memset(s_lean_win, 0, sizeof(s_lean_win));
    s_lean_win_idx = 0;
    s_lean_win_cnt = 0;
    s_q[0] = 1.0f; s_q[1] = 0.0f; s_q[2] = 0.0f; s_q[3] = 0.0f;
    s_err_int[0] = 0.0f; s_err_int[1] = 0.0f; s_err_int[2] = 0.0f;
    s_gyro_bias[0] = 0.0f; s_gyro_bias[1] = 0.0f; s_gyro_bias[2] = 0.0f;
    s_zero_g[0] = 1.0f; s_zero_g[1] = 0.0f; s_zero_g[2] = 0.0f;
    s_est_g[0] = 1.0f; s_est_g[1] = 0.0f; s_est_g[2] = 0.0f;
    s_lean_deg = 0.0f;
    s_pitch_deg = 0.0f;
    s_max_left = 0.0f;
    s_max_right = 0.0f;
    s_saved_max_l = 0.0f;
    s_saved_max_r = 0.0f;
    s_last_nvs_save_ms = 0;

    nvs_load_state();
    rebuild_zero_basis();
    ESP_LOGI(TAG, "QMI8658 6-DOF AHRS ready at 0x%02X (zero=[%.2f,%.2f,%.2f] maxL=%.1f maxR=%.1f)",
             found_addr, s_zero_g[0], s_zero_g[1], s_zero_g[2], s_max_left, s_max_right);
    return ESP_OK;
}

esp_err_t imu_qmi8658_update(imu_telemetry_t *out, float dt_sec, float gps_speed_kmh)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t raw[12] = {0};
    if (read_bytes(QMI8658_REG_AX_L, raw, sizeof(raw)) != ESP_OK) {
        return ESP_FAIL;
    }

    int16_t ax_r = (int16_t)((raw[1] << 8) | raw[0]);
    int16_t ay_r = (int16_t)((raw[3] << 8) | raw[2]);
    int16_t az_r = (int16_t)((raw[5] << 8) | raw[4]);
    int16_t gx_r = (int16_t)((raw[7] << 8) | raw[6]);
    int16_t gy_r = (int16_t)((raw[9] << 8) | raw[8]);
    int16_t gz_r = (int16_t)((raw[11] << 8) | raw[10]);

    /* +/-4g -> 8192 LSB/g; +/-512dps -> 64 LSB/dps */
    float raw_acc[3] = {(float)ax_r / 8192.0f, (float)ay_r / 8192.0f, (float)az_r / 8192.0f};
    float raw_gyr[3] = {(float)gx_r / 64.0f, (float)gy_r / 64.0f, (float)gz_r / 64.0f};
    for (int i = 0; i < 3; i++) {
        if (raw_gyr[i] > 250.0f) raw_gyr[i] = 250.0f;
        if (raw_gyr[i] < -250.0f) raw_gyr[i] = -250.0f;
    }

    if (dt_sec <= 0.0f || dt_sec > 0.25f) {
        dt_sec = 0.02f;
    }

    /* Stage 1 & 2 De-noise: 3-sample median spike rejection + 1st-order IIR LPF */
    if (!s_med_init) {
        for (int s = 0; s < 3; s++) {
            for (int c = 0; c < 3; c++) {
                s_acc_hist[c][s] = raw_acc[c];
                s_gyr_hist[c][s] = raw_gyr[c];
            }
        }
        memcpy(s_acc_lpf, raw_acc, sizeof(s_acc_lpf));
        memcpy(s_gyr_lpf, raw_gyr, sizeof(s_gyr_lpf));
        s_med_init = true;
    } else {
        for (int c = 0; c < 3; c++) {
            s_acc_hist[c][s_med_idx] = raw_acc[c];
            s_gyr_hist[c][s_med_idx] = raw_gyr[c];
            float am = median3f(s_acc_hist[c][0], s_acc_hist[c][1], s_acc_hist[c][2]);
            float gm = median3f(s_gyr_hist[c][0], s_gyr_hist[c][1], s_gyr_hist[c][2]);
            s_acc_lpf[c] += 0.25f * (am - s_acc_lpf[c]);
            s_gyr_lpf[c] += 0.40f * (gm - s_gyr_lpf[c]);
        }
        s_med_idx = (uint8_t)((s_med_idx + 1) % 3);
    }

    float ax = s_acc_lpf[0];
    float ay = s_acc_lpf[1];
    float az = s_acc_lpf[2];
    float gx = s_gyr_lpf[0];
    float gy = s_gyr_lpf[1];
    float gz = s_gyr_lpf[2];

    float acc_mag = sqrtf(ax * ax + ay * ay + az * az);
    float gyro_mag = fabsf(gx) + fabsf(gy) + fabsf(gz);
    bool moving = (gyro_mag > 6.5f) || (fabsf(acc_mag - 1.0f) > 0.08f);

    /* Slowly adapt 3-axis gyro zero-bias while stationary */
    if (gyro_mag < 3.5f && fabsf(acc_mag - 1.0f) < 0.06f) {
        s_gyro_bias[0] = 0.985f * s_gyro_bias[0] + 0.015f * gx;
        s_gyro_bias[1] = 0.985f * s_gyro_bias[1] + 0.015f * gy;
        s_gyro_bias[2] = 0.985f * s_gyro_bias[2] + 0.015f * gz;
    }

    /* Instant quaternion initialization from first valid gravity sample */
    if (!s_ahrs_init && acc_mag > 0.25f) {
        float anx = ax / acc_mag;
        float any = ay / acc_mag;
        float anz = az / acc_mag;
        if (anz > -0.9999f) {
            s_q[0] = 1.0f + anz;
            s_q[1] = any;
            s_q[2] = -anx;
            s_q[3] = 0.0f;
            float qn = sqrtf(s_q[0] * s_q[0] + s_q[1] * s_q[1] +
                             s_q[2] * s_q[2] + s_q[3] * s_q[3]);
            if (qn > 1e-6f) {
                s_q[0] /= qn; s_q[1] /= qn; s_q[2] /= qn; s_q[3] /= qn;
            }
        } else {
            s_q[0] = 0.0f; s_q[1] = 1.0f; s_q[2] = 0.0f; s_q[3] = 0.0f;
        }
        s_ahrs_init = true;
    }

    float wx_dps = gx - s_gyro_bias[0];
    float wy_dps = gy - s_gyro_bias[1];
    float wz_dps = gz - s_gyro_bias[2];

    /* Current estimated world-up vector in Body frame from quaternion */
    float vx = 2.0f * (s_q[1] * s_q[3] - s_q[0] * s_q[2]);
    float vy = 2.0f * (s_q[0] * s_q[1] + s_q[2] * s_q[3]);
    float vz = s_q[0] * s_q[0] - s_q[1] * s_q[1] - s_q[2] * s_q[2] + s_q[3] * s_q[3];

    /* World-vertical projected yaw rate (+CW turn) */
    float yaw_rate_raw = -(wx_dps * vx + wy_dps * vy + wz_dps * vz);
    float yaw_rate = (fabsf(yaw_rate_raw) < 0.6f) ? 0.0f : yaw_rate_raw;

    /* Adaptive Mahony gain scheduling for cornering centrifugal G compensation */
    float g_dev = fabsf(acc_mag - 1.0f);
    float abs_yaw = fabsf(yaw_rate_raw);
    float v_mps = (gps_speed_kmh > 3.0f) ? (gps_speed_kmh / 3.6f) : 0.0f;
    float centripetal_g = (v_mps * (abs_yaw * DEG2RAD)) / 9.80665f;

    float kp = 0.85f;
    float ki = 0.04f;
    if (acc_mag < 0.35f || acc_mag > 2.5f || g_dev > 0.16f || abs_yaw > 10.0f || centripetal_g > 0.12f) {
        kp = 0.0f;
        ki = 0.0f;
    } else if (g_dev > 0.07f || abs_yaw > 4.0f || centripetal_g > 0.05f) {
        kp = 0.12f;
        ki = 0.0f;
    }

    float wx = wx_dps * DEG2RAD;
    float wy = wy_dps * DEG2RAD;
    float wz = wz_dps * DEG2RAD;

    if (kp > 0.0f && acc_mag > 0.25f) {
        float anx = ax / acc_mag;
        float any = ay / acc_mag;
        float anz = az / acc_mag;
        float ex = any * vz - anz * vy;
        float ey = anz * vx - anx * vz;
        float ez = anx * vy - any * vx;

        if (ki > 0.0f) {
            float err[3] = {ex, ey, ez};
            for (int i = 0; i < 3; i++) {
                s_err_int[i] += ki * err[i] * dt_sec;
                if (s_err_int[i] > 0.15f) s_err_int[i] = 0.15f;
                if (s_err_int[i] < -0.15f) s_err_int[i] = -0.15f;
            }
        }
        wx += kp * ex;
        wy += kp * ey;
        wz += kp * ez;
    }
    wx += s_err_int[0];
    wy += s_err_int[1];
    wz += s_err_int[2];

    /* Quaternion integration & normalization */
    float half_dt = 0.5f * dt_sec;
    float q0 = s_q[0], q1 = s_q[1], q2 = s_q[2], q3 = s_q[3];
    float dq0 = (-q1 * wx - q2 * wy - q3 * wz) * half_dt;
    float dq1 = ( q0 * wx + q2 * wz - q3 * wy) * half_dt;
    float dq2 = ( q0 * wy - q1 * wz + q3 * wx) * half_dt;
    float dq3 = ( q0 * wz + q1 * wy - q2 * wx) * half_dt;

    s_q[0] = q0 + dq0;
    s_q[1] = q1 + dq1;
    s_q[2] = q2 + dq2;
    s_q[3] = q3 + dq3;
    float q_norm = sqrtf(s_q[0] * s_q[0] + s_q[1] * s_q[1] +
                         s_q[2] * s_q[2] + s_q[3] * s_q[3]);
    if (q_norm > 1e-6f) {
        s_q[0] /= q_norm;
        s_q[1] /= q_norm;
        s_q[2] /= q_norm;
        s_q[3] /= q_norm;
    } else {
        s_q[0] = 1.0f; s_q[1] = 0.0f; s_q[2] = 0.0f; s_q[3] = 0.0f;
    }

    /* Updated world-up vector in Body frame */
    vx = 2.0f * (s_q[1] * s_q[3] - s_q[0] * s_q[2]);
    vy = 2.0f * (s_q[0] * s_q[1] + s_q[2] * s_q[3]);
    vz = s_q[0] * s_q[0] - s_q[1] * s_q[1] - s_q[2] * s_q[2] + s_q[3] * s_q[3];
    s_est_g[0] = vx;
    s_est_g[1] = vy;
    s_est_g[2] = vz;

    /* Project onto zeroed 3D bike frame (u0, l0, f0) */
    float v_lat = vx * s_l0[0] + vy * s_l0[1] + vz * s_l0[2];
    float v_up  = vx * s_u0[0] + vy * s_u0[1] + vz * s_u0[2];
    float v_fwd = vx * s_f0[0] + vy * s_f0[1] + vz * s_f0[2];

    float raw_lean = atan2f(v_lat, sqrtf(v_up * v_up + v_fwd * v_fwd)) * RAD2DEG;
    if (raw_lean > 60.0f) raw_lean = 60.0f;
    if (raw_lean < -60.0f) raw_lean = -60.0f;

    /* Stage 3 De-noise: Slew-rate limit + post-EMA + 1.5 deg upright deadband */
    float max_step = 95.0f * dt_sec;
    float delta = raw_lean - s_lean_filt;
    if (delta > max_step) delta = max_step;
    if (delta < -max_step) delta = -max_step;
    float slewed = s_lean_filt + delta;
    s_lean_filt += 0.22f * (slewed - s_lean_filt);
    s_lean_deg = (fabsf(s_lean_filt) < 1.5f) ? 0.0f : s_lean_filt;

    s_pitch_deg = atan2f(v_fwd, sqrtf(v_up * v_up + v_lat * v_lat)) * RAD2DEG;

    /* Stage 4 De-noise: Sustained ~240ms window check before locking new Max L/R record */
    s_lean_win[s_lean_win_idx] = s_lean_filt;
    s_lean_win_idx = (uint8_t)((s_lean_win_idx + 1) % LEAN_SUSTAIN_SAMPLES);
    if (s_lean_win_cnt < LEAN_SUSTAIN_SAMPLES) {
        s_lean_win_cnt++;
    }
    if (s_lean_win_cnt == LEAN_SUSTAIN_SAMPLES) {
        float sustain_l = 90.0f;
        float sustain_r = 90.0f;
        for (int i = 0; i < LEAN_SUSTAIN_SAMPLES; i++) {
            float l_val = -s_lean_win[i];
            float r_val = s_lean_win[i];
            if (l_val < sustain_l) sustain_l = l_val;
            if (r_val < sustain_r) sustain_r = r_val;
        }
        if (sustain_l > s_max_left) {
            s_max_left = sustain_l;
        }
        if (sustain_r > s_max_right) {
            s_max_right = sustain_r;
        }
    }

    /* Persist new max lean records to NVS (throttled every >= 2s for flash endurance) */
    uint32_t now_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
    if ((s_max_left >= s_saved_max_l + 1.0f || s_max_right >= s_saved_max_r + 1.0f) &&
        (now_ms - s_last_nvs_save_ms >= 2000)) {
        s_last_nvs_save_ms = now_ms;
        nvs_save_max();
    }

    out->ok = true;
    out->lean_deg = s_lean_deg;
    out->pitch_deg = s_pitch_deg;
    out->max_left_deg = s_max_left;
    out->max_right_deg = s_max_right;
    out->yaw_rate_dps = yaw_rate;
    out->est_g[0] = s_est_g[0];
    out->est_g[1] = s_est_g[1];
    out->est_g[2] = s_est_g[2];
    out->is_moving = moving;
    return ESP_OK;
}

void imu_qmi8658_reset_max(void)
{
    s_max_left = 0.0f;
    s_max_right = 0.0f;
    memset(s_lean_win, 0, sizeof(s_lean_win));
    s_lean_win_idx = 0;
    s_lean_win_cnt = 0;
    nvs_save_max();
    ESP_LOGI(TAG, "Max lean records reset (NVS)");
}

void imu_qmi8658_zero_lean(void)
{
    s_zero_g[0] = s_est_g[0];
    s_zero_g[1] = s_est_g[1];
    s_zero_g[2] = s_est_g[2];
    rebuild_zero_basis();
    s_lean_filt = 0.0f;
    s_lean_deg = 0.0f;
    s_pitch_deg = 0.0f;
    memset(s_lean_win, 0, sizeof(s_lean_win));
    s_lean_win_idx = 0;
    s_lean_win_cnt = 0;
    nvs_save_zero();
    ESP_LOGI(TAG, "IMU 3D zeroed: g0=[%.3f,%.3f,%.3f] (NVS)",
             s_zero_g[0], s_zero_g[1], s_zero_g[2]);
}
