#include "imu_qmi8658.h"

#include <math.h>
#include <string.h>
#include "esp_log.h"

#define QMI8658_REG_WHO_AM_I 0x00
#define QMI8658_REG_CTRL1    0x02
#define QMI8658_REG_CTRL2    0x03
#define QMI8658_REG_CTRL3    0x04
#define QMI8658_REG_CTRL7    0x08
#define QMI8658_REG_AX_L     0x35

static const char *TAG = "imu_qmi8658";
static i2c_master_dev_handle_t s_dev = NULL;
static bool s_ready = false;
static float s_lean_deg = 0.0f;
static float s_max_left = 0.0f;
static float s_max_right = 0.0f;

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
    /* CTRL7: enable accel + gyro */
    write_reg(QMI8658_REG_CTRL7, 0x03);

    s_ready = true;
    s_lean_deg = 0.0f;
    s_max_left = 0.0f;
    s_max_right = 0.0f;
    ESP_LOGI(TAG, "QMI8658 ready at 0x%02X", found_addr);
    return ESP_OK;
}

esp_err_t imu_qmi8658_update(imu_telemetry_t *out, float dt_sec)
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
    float ax = (float)ax_r / 8192.0f;
    float ay = (float)ay_r / 8192.0f;
    float az = (float)az_r / 8192.0f;
    float gx = (float)gx_r / 64.0f;
    float gy = (float)gy_r / 64.0f;
    float gz = (float)gz_r / 64.0f;

    /* Roll angle across vertical display mount */
    float acc_angle = atan2f(ax, sqrtf(ay * ay + az * az)) * (180.0f / (float)M_PI);
    if (dt_sec <= 0.0f || dt_sec > 0.25f) {
        dt_sec = 0.04f;
    }
    s_lean_deg = 0.96f * (s_lean_deg + gy * dt_sec) + 0.04f * acc_angle;
    if (s_lean_deg > 60.0f) s_lean_deg = 60.0f;
    if (s_lean_deg < -60.0f) s_lean_deg = -60.0f;

    if (s_lean_deg < 0.0f && (-s_lean_deg) > s_max_left) {
        s_max_left = -s_lean_deg;
    } else if (s_lean_deg > 0.0f && s_lean_deg > s_max_right) {
        s_max_right = s_lean_deg;
    }

    float gyro_mag = fabsf(gx) + fabsf(gy) + fabsf(gz);
    float acc_mag = sqrtf(ax * ax + ay * ay + az * az);
    bool moving = (gyro_mag > 6.5f) || (fabsf(acc_mag - 1.0f) > 0.08f);

    out->ok = true;
    out->lean_deg = s_lean_deg;
    out->max_left_deg = s_max_left;
    out->max_right_deg = s_max_right;
    out->is_moving = moving;
    return ESP_OK;
}

void imu_qmi8658_reset_max(void)
{
    s_max_left = 0.0f;
    s_max_right = 0.0f;
}
