#include "ui_renderer.h"
#include "epd_290_bs.h"
#include "station_config.h"
#include "weather_api.h"

#include <stdio.h>
#include <string.h>

void ui_show_status(const char *line1, const char *line2) {
    epd_fill_screen(EPD_COLOR_WHITE);

    if (line1 && line1[0]) {
        int w = epd_text_width(line1, 2);
        int cx = (EPD_WIDTH - w) / 2;
        if (cx < 5) cx = 5;
        epd_draw_text(cx, 50, line1, 2, EPD_COLOR_BLACK);
    }

    if (line2 && line2[0]) {
        int w = epd_text_width(line2, 1);
        int cx = (EPD_WIDTH - w) / 2;
        if (cx < 5) cx = 5;
        epd_draw_text(cx, 75, line2, 1, EPD_COLOR_BLACK);
    }

    epd_draw_rect(0, 0, EPD_WIDTH, EPD_HEIGHT, EPD_COLOR_BLACK);
    epd_refresh_full();
}

void ui_show_weather(const station_data_t *d) {
    if (!d) return;

    char buf[40];
    epd_fill_screen(EPD_COLOR_WHITE);

    /* ---- Header ---- */
    epd_draw_text(5, 5, STATION_CITY, 2, EPD_COLOR_BLACK);

    int c_end = 5 + (int)strlen(STATION_CITY) * 12;
    int r_edge = 245;
    int d_ctr = c_end + (r_edge - c_end) / 2;
    int d_st = d_ctr - ((int)strlen(d->date_str) * 6) / 2;
    if (d_st < c_end + 5) d_st = c_end + 5;
    if (d->date_str[0]) {
        epd_draw_text(d_st, 8, d->date_str, 1, EPD_COLOR_BLACK);
    }

    snprintf(buf, sizeof(buf), "Bat:%d%%", d->battery_pct);
    epd_draw_text(245, 8, buf, 1, EPD_COLOR_BLACK);

    epd_draw_text(5, 22, weather_code_to_text(d->weather_code), 1, EPD_COLOR_BLACK);

    int bars = 0;
    if (d->wifi_rssi > -55)      bars = 4;
    else if (d->wifi_rssi > -65) bars = 3;
    else if (d->wifi_rssi > -75) bars = 2;
    else if (d->wifi_rssi > -85) bars = 1;

    snprintf(buf, sizeof(buf), "WiFi%.*s", bars, "||||");
    epd_draw_text(245, 22, buf, 1, EPD_COLOR_BLACK);

    epd_draw_hline(0, 31, EPD_WIDTH, EPD_COLOR_BLACK);

    /* ---- Left: Outdoor ---- */
    epd_draw_text(5, 33, "Outdoor:", 1, EPD_COLOR_BLACK);
    epd_draw_text(175, 33, "Indoor:", 1, EPD_COLOR_BLACK);

    char ot[16];
    snprintf(ot, sizeof(ot), "%.1f", (double)d->outdoor_temp);
    int ot_len = (int)strlen(ot);
    int otw = ot_len * 18 + 16 + 18;
    int otx = (168 - otw) / 2;
    if (otx < 3) otx = 3;
    epd_draw_text(otx, 42, ot, 3, EPD_COLOR_BLACK);
    epd_draw_text(otx + ot_len * 18 + 2, 45, "o", 2, EPD_COLOR_BLACK);
    epd_draw_text(otx + ot_len * 18 + 16, 42, "C", 3, EPD_COLOR_BLACK);

    snprintf(buf, sizeof(buf), "Feels:%.1foC", (double)d->feel_temp);
    epd_draw_text(5, 68, buf, 1, EPD_COLOR_BLACK);
    snprintf(buf, sizeof(buf), "Humidity:%.0f%%", (double)d->outdoor_hum);
    epd_draw_text(5, 78, buf, 1, EPD_COLOR_BLACK);

    epd_draw_vline(168, 32, 67, EPD_COLOR_BLACK);

    /* ---- Right: Indoor ---- */
    char it[16];
    snprintf(it, sizeof(it), "%.1f", (double)d->indoor_temp);
    int it_len = (int)strlen(it);
    int itc = 172 + (124 - (it_len * 12 + 6 + 12)) / 2;
    if (itc < 172) itc = 172;
    epd_draw_text(itc, 49, it, 2, EPD_COLOR_BLACK);
    epd_draw_text(itc + it_len * 12 + 2, 51, "o", 1, EPD_COLOR_BLACK);
    epd_draw_text(itc + it_len * 12 + 8, 49, "C", 2, EPD_COLOR_BLACK);

    snprintf(buf, sizeof(buf), "Humidity:%.0f%%", (double)d->indoor_hum);
    epd_draw_text(175, 74, buf, 1, EPD_COLOR_BLACK);
    snprintf(buf, sizeof(buf), "Pressure:%.1fhPa", (double)d->indoor_press_hpa);
    epd_draw_text(175, 84, buf, 1, EPD_COLOR_BLACK);

    epd_draw_hline(0, 98, EPD_WIDTH, EPD_COLOR_BLACK);

    /* ---- Footer ---- */
    snprintf(buf, sizeof(buf), "Rain:%.1fmm", (double)d->rain_mm);
    epd_draw_text(5, 102, buf, 1, EPD_COLOR_BLACK);
    snprintf(buf, sizeof(buf), "Clouds:%.0f%%", (double)d->cloud_cover);
    epd_draw_text(80, 102, buf, 1, EPD_COLOR_BLACK);
    snprintf(buf, sizeof(buf), "Wind:%.1fm/s", (double)d->wind_speed);
    epd_draw_text(155, 102, buf, 1, EPD_COLOR_BLACK);

    if (d->wind_dir >= 0) {
        static const char *dirs[8] = { "N", "NE", "E", "SE", "S", "SW", "W", "NW" };
        int idx = ((int)((d->wind_dir + 22.5f) / 45.0f)) % 8;
        snprintf(buf, sizeof(buf), "Dir:%s", dirs[idx]);
    } else {
        snprintf(buf, sizeof(buf), "Dir:--");
    }
    epd_draw_text(225, 102, buf, 1, EPD_COLOR_BLACK);

    snprintf(buf, sizeof(buf), "[%s]", d->time_str);
    epd_draw_text(5, 116, buf, 1, EPD_COLOR_BLACK);
    epd_draw_text(240, 116, d->btn_wake ? "MANUAL" : "AUTO", 1, EPD_COLOR_BLACK);

    epd_draw_rect(0, 0, EPD_WIDTH, EPD_HEIGHT, EPD_COLOR_BLACK);
    epd_refresh_full();
}
