#include "pmu_axp2101.h"

#include <string.h>
#include "esp_log.h"

#define AXP2101_ADDR            0x34
#define AXP2101_REG_STATUS1     0x00
#define AXP2101_REG_STATUS2     0x01
#define AXP2101_REG_CHIP_ID     0x03
#define AXP2101_REG_COMMON_CFG  0x10
#define AXP2101_REG_CHG_GAUGE   0x18
#define AXP2101_REG_PWROFF_EN   0x22
#define AXP2101_REG_PWR_OFF_CFG 0x27
#define AXP2101_REG_ADC_EN      0x30
#define AXP2101_REG_VBAT_H      0x34
#define AXP2101_REG_VBAT_L      0x35
#define AXP2101_REG_VBUS_H      0x38
#define AXP2101_REG_VBUS_L      0x39
#define AXP2101_REG_IRQ_EN1     0x41
#define AXP2101_REG_IRQ_STAT1   0x49
#define AXP2101_REG_ICC_CHG     0x62
#define AXP2101_REG_TERM_VOLT   0x64
#define AXP2101_REG_BAT_PCT     0xA4

static const char *TAG = "pmu_axp2101";
static i2c_master_dev_handle_t s_dev = NULL;
static bool s_ready = false;

static esp_err_t read_reg(uint8_t reg, uint8_t *val)
{
    if (!s_dev) {
        return ESP_ERR_INVALID_STATE;
    }
    return i2c_master_transmit_receive(s_dev, &reg, 1, val, 1, 50);
}

static esp_err_t write_reg(uint8_t reg, uint8_t val)
{
    if (!s_dev) {
        return ESP_ERR_INVALID_STATE;
    }
    uint8_t buf[2] = {reg, val};
    return i2c_master_transmit(s_dev, buf, sizeof(buf), 50);
}

static uint8_t estimate_pct_from_mv(uint16_t mv)
{
    if (mv >= 4180) return 100;
    if (mv <= 3300) return 0;
    return (uint8_t)(((uint32_t)(mv - 3300) * 100U) / (4180U - 3300U));
}

esp_err_t pmu_axp2101_init(i2c_master_bus_handle_t bus)
{
    if (!bus) {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_dev) {
        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = AXP2101_ADDR,
            .scl_speed_hz = 400000,
        };
        esp_err_t err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "add device failed: %s", esp_err_to_name(err));
            return err;
        }
    }

    uint8_t chip_id = 0;
    esp_err_t err = read_reg(AXP2101_REG_CHIP_ID, &chip_id);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "AXP2101 not responding at 0x34 (%s)", esp_err_to_name(err));
        s_ready = false;
        return err;
    }

    /* Enable battery fuel gauge (bit 3) and cell charging (bit 1) while preserving other bits */
    uint8_t cfg18 = 0;
    if (read_reg(AXP2101_REG_CHG_GAUGE, &cfg18) == ESP_OK) {
        cfg18 |= (1U << 3) | (1U << 1);
        write_reg(AXP2101_REG_CHG_GAUGE, cfg18);
    }

    /* Enable VBAT (bit 0), VBUS (bit 2), VSYS (bit 3), Die Temp (bit 4) ADC channels */
    uint8_t adc_en = 0;
    if (read_reg(AXP2101_REG_ADC_EN, &adc_en) == ESP_OK) {
        adc_en |= (1U << 0) | (1U << 2) | (1U << 3) | (1U << 4);
        write_reg(AXP2101_REG_ADC_EN, adc_en);
    }

    /* Safe 3.7V LiPo charge profile: 300mA constant current (0x09) + 4.2V termination (0x03) */
    write_reg(AXP2101_REG_ICC_CHG, 0x09);
    write_reg(AXP2101_REG_TERM_VOLT, 0x03);

    /* PWR key: enable long-press power-off (bit1=1, bit0=0), 2s long IRQ + 4s HW off + 512ms on */
    uint8_t pwroff_en = 0;
    if (read_reg(AXP2101_REG_PWROFF_EN, &pwroff_en) == ESP_OK) {
        pwroff_en = (pwroff_en | (1U << 1)) & (uint8_t)~(1U << 0);
        write_reg(AXP2101_REG_PWROFF_EN, pwroff_en);
    }
    write_reg(AXP2101_REG_PWR_OFF_CFG, 0x21);
    uint8_t irq_en1 = 0;
    if (read_reg(AXP2101_REG_IRQ_EN1, &irq_en1) == ESP_OK) {
        irq_en1 |= (1U << 3) | (1U << 2); /* PKEY short + long press IRQs */
        write_reg(AXP2101_REG_IRQ_EN1, irq_en1);
    }
    /* Clear any latched PWR key IRQs on boot */
    write_reg(AXP2101_REG_IRQ_STAT1, (1U << 3) | (1U << 2));

    s_ready = true;
    ESP_LOGI(TAG, "AXP2101 ready (chip_id=0x%02X)", chip_id);
    return ESP_OK;
}

esp_err_t pmu_axp2101_read(pmu_telemetry_t *out)
{
    if (!out) {
        return ESP_ERR_INVALID_ARG;
    }
    memset(out, 0, sizeof(*out));

    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }

    uint8_t s1 = 0, s2 = 0, vh = 0, vl = 0, bh = 0, bl = 0, pct = 0;
    esp_err_t err = read_reg(AXP2101_REG_STATUS1, &s1);
    err |= read_reg(AXP2101_REG_STATUS2, &s2);
    err |= read_reg(AXP2101_REG_VBAT_H, &vh);
    err |= read_reg(AXP2101_REG_VBAT_L, &vl);
    err |= read_reg(AXP2101_REG_VBUS_H, &bh);
    err |= read_reg(AXP2101_REG_VBUS_L, &bl);
    err |= read_reg(AXP2101_REG_BAT_PCT, &pct);

    if (err != ESP_OK) {
        return ESP_FAIL;
    }

    out->ok = true;
    out->vbus_good = ((s1 & (1U << 5)) != 0);
    out->bat_present = ((s1 & (1U << 3)) != 0);

    uint8_t dir = (s2 >> 5) & 0x03;
    uint8_t chg_state = s2 & 0x07;
    out->is_charging = (dir == 0x01);
    out->charge_done = (chg_state == 0x04);

    uint16_t raw_vbat = (uint16_t)(((vh & 0x3F) << 8) | vl);
    uint16_t raw_vbus = (uint16_t)(((bh & 0x3F) << 8) | bl);
    out->bat_mv = out->bat_present ? raw_vbat : 0;
    out->vbus_mv = raw_vbus;

    if (!out->bat_present) {
        out->percent = 0;
    } else if (pct <= 100) {
        out->percent = pct;
    } else {
        out->percent = estimate_pct_from_mv(out->bat_mv);
    }

    return ESP_OK;
}

pmu_pwr_key_evt_t pmu_axp2101_poll_pwr_key(void)
{
    if (!s_ready) {
        return PMU_PWR_KEY_NONE;
    }
    uint8_t stat = 0;
    if (read_reg(AXP2101_REG_IRQ_STAT1, &stat) != ESP_OK) {
        return PMU_PWR_KEY_NONE;
    }
    if (stat & (1U << 2)) {
        write_reg(AXP2101_REG_IRQ_STAT1, (1U << 3) | (1U << 2));
        return PMU_PWR_KEY_LONG;
    }
    if (stat & (1U << 3)) {
        write_reg(AXP2101_REG_IRQ_STAT1, (1U << 3));
        return PMU_PWR_KEY_SHORT;
    }
    return PMU_PWR_KEY_NONE;
}

void pmu_axp2101_power_off(void)
{
    if (!s_ready) {
        return;
    }
    uint8_t cfg10 = 0;
    if (read_reg(AXP2101_REG_COMMON_CFG, &cfg10) == ESP_OK) {
        ESP_LOGW(TAG, "Powering off via AXP2101");
        write_reg(AXP2101_REG_COMMON_CFG, cfg10 | 0x01U);
    }
}
