#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef struct {
    /* Outdoor (Open-Meteo) */
    float outdoor_temp;
    float outdoor_hum;
    float wind_speed;
    float feel_temp;
    float rain_mm;
    float cloud_cover;
    int   weather_code;
    int   wind_dir;

    /* Indoor (BME280) */
    float indoor_temp;
    float indoor_hum;
    float indoor_press_hpa;

    /* System & status */
    int   battery_pct;
    int   wifi_rssi;
    int   boot_count;
    bool  data_ok;
    bool  btn_wake;

    /* Formatted time strings */
    char  time_str[8];   /* "HH:MM" or "--:--" */
    char  date_str[20];  /* "Sun 17-5-2026" */
} station_data_t;
