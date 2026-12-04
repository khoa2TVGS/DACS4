/*
 * Desktop Weather Station — ESP32 + E-Ink 2.9" + BME280 (ESP-IDF Port)
 *
 * HW: ESP32-WROOM-32D, E-Ink 2.9" WeAct (SSD1680), BME280 (I2C 0x76),
 *     Button GPIO33, Buzzer GPIO14, Green/Red LED GPIO12/13,
 *     ADC GPIO34 (100k/100k voltage divider for battery sensing).
 * Power: Li-Po -> TP4056 -> SW1 -> MT3608 5V -> ESP32 VIN -> AMS1117 -> 3.3V
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "bme280.h"
#include "board_io.h"
#include "epd_290_bs.h"
#include "influxdb.h"
#include "net_wifi.h"
#include "station_config.h"
#include "station_types.h"
#include "ui_renderer.h"
#include "weather_api.h"

static const char *TAG = "weather_station";

typedef struct {
    int   boot_cnt;
    int   weather_code;
    int   wind_dir;
    float outdoor_temp;
    float outdoor_hum;
    float wind_speed;
    float feel_temp;
    float rain_mm;
    float cloud_cover;
    float indoor_temp;
    float indoor_hum;
    float indoor_press_hpa;
    bool  ok;
} rtc_cache_t;

static RTC_DATA_ATTR rtc_cache_t s_rtc = {
    .boot_cnt = 0,
    .weather_code = -1,
    .wind_dir = -1,
    .ok = false,
};

void app_main(void) {
    board_disable_brownout();
    vTaskDelay(pdMS_TO_TICKS(300));

    s_rtc.boot_cnt++;
    ESP_LOGI(TAG, "=== ESP32+EINK WEATHER STATION (ESP-IDF) ===");
    ESP_LOGI(TAG, "[Boot] #%d", s_rtc.boot_cnt);

    board_io_init();

    station_data_t data = {
        .weather_code = -1,
        .wind_dir = -1,
        .battery_pct = 100,
        .boot_count = s_rtc.boot_cnt,
        .data_ok = false,
        .btn_wake = board_woke_from_button(),
        .time_str = "--:--",
        .date_str = "",
    };

    if (data.btn_wake) {
        ESP_LOGI(TAG, "[Wake] BUTTON");
        board_beep_ok();
    } else {
        ESP_LOGI(TAG, "[Wake] TIMER");
    }

    (void)bme280_init();
    (void)epd_init();

    bool first_boot = (s_rtc.boot_cnt == 1);

    /* Phase 1: WiFi + NTP */
    if (first_boot) {
        board_set_leds(false, true);
        ui_show_status("Connecting WiFi + NTP...", STATION_WIFI_SSID);
    } else {
        ui_show_status("Updating...", "");
    }

    if (!net_wifi_connect()) {
        ui_show_status("WIFI ERROR", "Check router");
        epd_power_off();
        board_beep_err();
        net_wifi_disconnect();
        bme280_deinit();
        board_enter_deep_sleep(STATION_SLEEP_US);
    }
    if (first_boot) board_set_leds(false, false);

    net_ntp_sync(data.time_str, sizeof(data.time_str),
                 data.date_str, sizeof(data.date_str));

    /* Phase 2: Sensor + Weather API (with RTC memory fallback) */
    if (first_boot) {
        board_set_leds(false, true);
        ui_show_status("Calling API...", "Fetching weather data");
    }

    bool sensor_ok = bme280_read(&data.indoor_temp, &data.indoor_hum, &data.indoor_press_hpa);
    if (!sensor_ok && s_rtc.ok) {
        data.indoor_temp = s_rtc.indoor_temp;
        data.indoor_hum = s_rtc.indoor_hum;
        data.indoor_press_hpa = s_rtc.indoor_press_hpa;
    }

    if (weather_api_fetch(&data)) {
        data.data_ok = true;
        s_rtc.outdoor_temp = data.outdoor_temp;
        s_rtc.outdoor_hum = data.outdoor_hum;
        s_rtc.weather_code = data.weather_code;
        s_rtc.wind_speed = data.wind_speed;
        s_rtc.feel_temp = data.feel_temp;
        s_rtc.rain_mm = data.rain_mm;
        s_rtc.cloud_cover = data.cloud_cover;
        s_rtc.wind_dir = data.wind_dir;
        s_rtc.indoor_temp = data.indoor_temp;
        s_rtc.indoor_hum = data.indoor_hum;
        s_rtc.indoor_press_hpa = data.indoor_press_hpa;
        s_rtc.ok = true;
    } else if (s_rtc.ok) {
        data.outdoor_temp = s_rtc.outdoor_temp;
        data.outdoor_hum = s_rtc.outdoor_hum;
        data.weather_code = s_rtc.weather_code;
        data.wind_speed = s_rtc.wind_speed;
        data.feel_temp = s_rtc.feel_temp;
        data.rain_mm = s_rtc.rain_mm;
        data.cloud_cover = s_rtc.cloud_cover;
        data.wind_dir = s_rtc.wind_dir;
        if (sensor_ok) {
            s_rtc.indoor_temp = data.indoor_temp;
            s_rtc.indoor_hum = data.indoor_hum;
            s_rtc.indoor_press_hpa = data.indoor_press_hpa;
        }
        data.data_ok = true;
    }

    if (first_boot) board_set_leds(false, false);

    /* Phase 3: Display + Telemetry + Deep Sleep */
    data.battery_pct = board_read_battery_pct();
    data.wifi_rssi = net_wifi_get_rssi();

    ui_show_weather(&data);

    bool influx_ok = influxdb_send(&data);
    ESP_LOGI(TAG, "%s", influx_ok ? "[InfluxDB] Send Success" : "[InfluxDB] Skipped/Send Failed");

    board_set_leds(true, false);
    vTaskDelay(pdMS_TO_TICKS(300));
    board_set_leds(false, false);

    net_wifi_disconnect();
    bme280_deinit();
    epd_power_off();
    vTaskDelay(pdMS_TO_TICKS(500));

    board_enter_deep_sleep(STATION_SLEEP_US);
}
