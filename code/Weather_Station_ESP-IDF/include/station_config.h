#pragma once

#include <stdint.h>
#include "driver/gpio.h"

/* -------------------- WiFi -------------------- */
#ifndef STATION_WIFI_SSID
#define STATION_WIFI_SSID "WiFi_Name"
#endif

#ifndef STATION_WIFI_PASS
#define STATION_WIFI_PASS "Password"
#endif

#define STATION_WIFI_CONNECT_TIMEOUT_MS 6000

/* -------------------- Location & Schedule -------------------- */
#define STATION_LAT       16.0544f
#define STATION_LON       108.2022f
#define STATION_CITY      "Da Nang"

#define STATION_SLEEP_MIN 15ULL
#define STATION_SLEEP_US  (STATION_SLEEP_MIN * 60ULL * 1000000ULL)

/* -------------------- NTP & Timezone -------------------- */
#define STATION_NTP_SERVER_1     "pool.ntp.org"
#define STATION_NTP_SERVER_2     "time.nist.gov"
#define STATION_NTP_TIMEOUT_MS   2000
/* POSIX TZ for UTC+7 (sign is inverted in POSIX TZ format) */
#define STATION_TZ_POSIX         "ICT-7"

/* -------------------- InfluxDB Cloud v2 -------------------- */
/* Replace STATION_INFLUXDB_TOKEN with your bucket write token (leave YOUR_* to skip upload). */
#define STATION_INFLUXDB_URL     "https://eu-central-1-1.aws.cloud2.influxdata.com"
#define STATION_INFLUXDB_BUCKET  "weather_station"
#define STATION_INFLUXDB_ORG     "72796a24d91ea09c"
#ifndef STATION_INFLUXDB_TOKEN
#define STATION_INFLUXDB_TOKEN   "YOUR_INFLUXDB_TOKEN"
#endif

#define STATION_DEVICE_ID        "weather_station_01"
#define STATION_DEVICE_LOCATION  "da_nang"

/* -------------------- Hardware Pinout (ESP32-WROOM-32D) -------------------- */
#define PIN_EPD_MOSI   GPIO_NUM_23
#define PIN_EPD_SCLK   GPIO_NUM_18
#define PIN_EPD_CS     GPIO_NUM_5
#define PIN_EPD_DC     GPIO_NUM_17
#define PIN_EPD_RST    GPIO_NUM_16
#define PIN_EPD_BUSY   GPIO_NUM_4

#define PIN_I2C_SDA    GPIO_NUM_21
#define PIN_I2C_SCL    GPIO_NUM_22
#define BME280_I2C_ADDR 0x76

#define PIN_BTN_WAKE   GPIO_NUM_33
#define PIN_BUZZER     GPIO_NUM_14
#define PIN_LED_G      GPIO_NUM_12
#define PIN_LED_R      GPIO_NUM_13
#define PIN_BAT_ADC    GPIO_NUM_34
