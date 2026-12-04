#include "bme280.h"
#include "station_config.h"

#include <math.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "bme280";

#define BME280_REG_DIG_T1    0x88
#define BME280_REG_CHIP_ID   0xD0
#define BME280_REG_RESET     0xE0
#define BME280_REG_DIG_H2    0xE1
#define BME280_REG_CTRL_HUM  0xF2
#define BME280_REG_STATUS    0xF3
#define BME280_REG_CTRL_MEAS 0xF4
#define BME280_REG_CONFIG    0xF5
#define BME280_REG_PRESS_MSB 0xF7

#define BME280_CHIP_ID_VAL   0x60
#define BME280_RESET_CMD     0xB6
#define BME280_I2C_TIMEOUT_MS 100

typedef struct {
    uint16_t dig_T1;
    int16_t  dig_T2;
    int16_t  dig_T3;
    uint16_t dig_P1;
    int16_t  dig_P2;
    int16_t  dig_P3;
    int16_t  dig_P4;
    int16_t  dig_P5;
    int16_t  dig_P6;
    int16_t  dig_P7;
    int16_t  dig_P8;
    int16_t  dig_P9;
    uint8_t  dig_H1;
    int16_t  dig_H2;
    uint8_t  dig_H3;
    int16_t  dig_H4;
    int16_t  dig_H5;
    int8_t   dig_H6;
} bme280_calib_t;

static i2c_master_bus_handle_t s_bus = NULL;
static i2c_master_dev_handle_t s_dev = NULL;
static bme280_calib_t s_cal;
static bool s_ready = false;

static esp_err_t reg_read(uint8_t reg, uint8_t *buf, size_t len) {
    return i2c_master_transmit_receive(s_dev, &reg, 1, buf, len, BME280_I2C_TIMEOUT_MS);
}

static esp_err_t reg_write(uint8_t reg, uint8_t val) {
    uint8_t payload[2] = { reg, val };
    return i2c_master_transmit(s_dev, payload, sizeof(payload), BME280_I2C_TIMEOUT_MS);
}

static uint16_t u16_le(const uint8_t *p) {
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static int16_t s16_le(const uint8_t *p) {
    return (int16_t)u16_le(p);
}

static esp_err_t load_calibration(void) {
    uint8_t c1[26] = { 0 };
    uint8_t c2[7] = { 0 };

    esp_err_t err = reg_read(BME280_REG_DIG_T1, c1, sizeof(c1));
    if (err != ESP_OK) return err;
    err = reg_read(BME280_REG_DIG_H2, c2, sizeof(c2));
    if (err != ESP_OK) return err;

    s_cal.dig_T1 = u16_le(&c1[0]);
    s_cal.dig_T2 = s16_le(&c1[2]);
    s_cal.dig_T3 = s16_le(&c1[4]);

    s_cal.dig_P1 = u16_le(&c1[6]);
    s_cal.dig_P2 = s16_le(&c1[8]);
    s_cal.dig_P3 = s16_le(&c1[10]);
    s_cal.dig_P4 = s16_le(&c1[12]);
    s_cal.dig_P5 = s16_le(&c1[14]);
    s_cal.dig_P6 = s16_le(&c1[16]);
    s_cal.dig_P7 = s16_le(&c1[18]);
    s_cal.dig_P8 = s16_le(&c1[20]);
    s_cal.dig_P9 = s16_le(&c1[22]);

    s_cal.dig_H1 = c1[25];
    s_cal.dig_H2 = s16_le(&c2[0]);
    s_cal.dig_H3 = c2[2];

    uint16_t h4_raw = ((uint16_t)c2[3] << 4) | (c2[4] & 0x0FU);
    s_cal.dig_H4 = (h4_raw & 0x0800U) ? (int16_t)(h4_raw | 0xF000U) : (int16_t)h4_raw;

    uint16_t h5_raw = ((uint16_t)c2[5] << 4) | ((uint16_t)c2[4] >> 4);
    s_cal.dig_H5 = (h5_raw & 0x0800U) ? (int16_t)(h5_raw | 0xF000U) : (int16_t)h5_raw;

    s_cal.dig_H6 = (int8_t)c2[6];
    return ESP_OK;
}

esp_err_t bme280_init(void) {
    i2c_master_bus_config_t bus_cfg = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = PIN_I2C_SDA,
        .scl_io_num = PIN_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };

    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus init failed: %s", esp_err_to_name(err));
        return err;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = BME280_I2C_ADDR,
        .scl_speed_hz = 100000,
    };

    err = i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "BME280 add device failed: %s", esp_err_to_name(err));
        return err;
    }

    uint8_t chip_id = 0;
    err = reg_read(BME280_REG_CHIP_ID, &chip_id, 1);
    if (err != ESP_OK || chip_id != BME280_CHIP_ID_VAL) {
        ESP_LOGE(TAG, "BME280 not found at 0x%02X (err=%s, id=0x%02X)",
                 BME280_I2C_ADDR, esp_err_to_name(err), chip_id);
        return (err != ESP_OK) ? err : ESP_ERR_NOT_FOUND;
    }

    /* Soft reset and wait for NVM calibration copy */
    (void)reg_write(BME280_REG_RESET, BME280_RESET_CMD);
    vTaskDelay(pdMS_TO_TICKS(5));

    for (int i = 0; i < 10; i++) {
        uint8_t status = 0;
        if (reg_read(BME280_REG_STATUS, &status, 1) == ESP_OK && (status & 0x01U) == 0) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(2));
    }

    err = load_calibration();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Calibration read failed: %s", esp_err_to_name(err));
        return err;
    }

    /* Match Arduino: MODE_FORCED, x1 T/P/H oversampling, IIR filter OFF */
    err = reg_write(BME280_REG_CONFIG, 0x00);
    if (err == ESP_OK) err = reg_write(BME280_REG_CTRL_HUM, 0x01);
    if (err == ESP_OK) err = reg_write(BME280_REG_CTRL_MEAS, 0x24); /* sleep until forced */

    if (err == ESP_OK) {
        s_ready = true;
        ESP_LOGI(TAG, "BME280 initialized (addr 0x%02X)", BME280_I2C_ADDR);
    }
    return err;
}

bool bme280_read(float *temp_c, float *hum_pct, float *press_hpa) {
    if (!s_ready || !temp_c || !hum_pct || !press_hpa) {
        return false;
    }

    /* Trigger single forced measurement: osrs_h=x1, osrs_t=x1, osrs_p=x1, mode=Forced (0x01) */
    if (reg_write(BME280_REG_CTRL_HUM, 0x01) != ESP_OK ||
        reg_write(BME280_REG_CTRL_MEAS, 0x25) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start forced measurement");
        return false;
    }

    /* Wait until measuring bit (bit 3) clears (~9.3 ms max at x1/x1/x1) */
    for (int i = 0; i < 25; i++) {
        vTaskDelay(pdMS_TO_TICKS(2));
        uint8_t status = 0;
        if (reg_read(BME280_REG_STATUS, &status, 1) == ESP_OK && (status & 0x08U) == 0) {
            break;
        }
    }

    uint8_t raw[8] = { 0 };
    if (reg_read(BME280_REG_PRESS_MSB, raw, sizeof(raw)) != ESP_OK) {
        ESP_LOGE(TAG, "Burst read failed");
        return false;
    }

    int32_t adc_p = ((int32_t)raw[0] << 12) | ((int32_t)raw[1] << 4) | ((int32_t)raw[2] >> 4);
    int32_t adc_t = ((int32_t)raw[3] << 12) | ((int32_t)raw[4] << 4) | ((int32_t)raw[5] >> 4);
    int32_t adc_h = ((int32_t)raw[6] << 8) | (int32_t)raw[7];

    /* Bosch BME280 datasheet section 8.1 double-precision compensation */
    double v1 = ((double)adc_t / 16384.0 - (double)s_cal.dig_T1 / 1024.0) * (double)s_cal.dig_T2;
    double v2 = (((double)adc_t / 131072.0 - (double)s_cal.dig_T1 / 8192.0) *
                 ((double)adc_t / 131072.0 - (double)s_cal.dig_T1 / 8192.0)) * (double)s_cal.dig_T3;
    double t_fine = v1 + v2;
    float t = (float)(t_fine / 5120.0);

    double p1 = (t_fine / 2.0) - 64000.0;
    double p2 = p1 * p1 * ((double)s_cal.dig_P6) / 32768.0;
    p2 = p2 + p1 * ((double)s_cal.dig_P5) * 2.0;
    p2 = (p2 / 4.0) + (((double)s_cal.dig_P4) * 65536.0);
    p1 = (((double)s_cal.dig_P3) * p1 * p1 / 524288.0 + ((double)s_cal.dig_P2) * p1) / 524288.0;
    p1 = (1.0 + p1 / 32768.0) * ((double)s_cal.dig_P1);
    float p_hpa = 0.0f;
    if (p1 != 0.0) {
        double p = 1048576.0 - (double)adc_p;
        p = (p - (p2 / 4096.0)) * 6250.0 / p1;
        p1 = ((double)s_cal.dig_P9) * p * p / 2147483648.0;
        p2 = p * ((double)s_cal.dig_P8) / 32768.0;
        p = p + (p1 + p2 + ((double)s_cal.dig_P7)) / 16.0;
        p_hpa = (float)(p / 100.0);
    }

    double h = t_fine - 76800.0;
    h = ((double)adc_h - ((double)s_cal.dig_H4 * 64.0 + (double)s_cal.dig_H5 / 16384.0 * h)) *
        ((double)s_cal.dig_H2 / 65536.0 *
         (1.0 + (double)s_cal.dig_H6 / 67108864.0 * h *
          (1.0 + (double)s_cal.dig_H3 / 67108864.0 * h)));
    h = h * (1.0 - (double)s_cal.dig_H1 * h / 524288.0);
    if (h > 100.0) h = 100.0;
    if (h < 0.0)   h = 0.0;
    float rh = (float)h;

    *temp_c = t;
    *hum_pct = rh;
    *press_hpa = p_hpa;

    return !(isnan(t) || t < -40.0f || t > 85.0f ||
             isnan(rh) || rh < 0.0f || rh > 100.0f);
}

void bme280_deinit(void) {
    if (s_dev) {
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
    }
    if (s_bus) {
        i2c_del_master_bus(s_bus);
        s_bus = NULL;
    }
    s_ready = false;
}
