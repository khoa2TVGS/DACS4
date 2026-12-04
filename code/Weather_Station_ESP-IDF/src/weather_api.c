#include "weather_api.h"
#include "net_wifi.h"
#include "station_config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_http_client.h"
#include "esp_log.h"

static const char *TAG = "weather_api";

#define API_RESP_BUF_SIZE 2048

typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
} http_buf_t;

static char s_resp_buf[API_RESP_BUF_SIZE];

static esp_err_t http_event_cb(esp_http_client_event_t *evt) {
    http_buf_t *dst = (http_buf_t *)evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_DATA && dst && evt->data && evt->data_len > 0) {
        size_t avail = (dst->cap > dst->len + 1) ? (dst->cap - dst->len - 1) : 0;
        size_t copy = ((size_t)evt->data_len < avail) ? (size_t)evt->data_len : avail;
        if (copy > 0) {
            memcpy(dst->buf + dst->len, evt->data, copy);
            dst->len += copy;
            dst->buf[dst->len] = '\0';
        }
    }
    return ESP_OK;
}

/* Locate the inner bounds of `"current": { ... }` inside Open-Meteo JSON. */
static bool find_json_object(const char *json, const char *key,
                             const char **out_start, const char **out_end) {
    char pattern[48];
    int plen = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (plen <= 0 || (size_t)plen >= sizeof(pattern)) return false;

    const char *p = json;
    while ((p = strstr(p, pattern)) != NULL) {
        p += plen;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p != ':') continue;
        p++;
        while (*p && isspace((unsigned char)*p)) p++;
        if (*p != '{') continue;

        const char *start = p;
        int depth = 0;
        bool in_str = false;
        for (; *p; p++) {
            if (*p == '"' && (p == start || p[-1] != '\\')) {
                in_str = !in_str;
            } else if (!in_str) {
                if (*p == '{') {
                    depth++;
                } else if (*p == '}') {
                    depth--;
                    if (depth == 0) {
                        *out_start = start;
                        *out_end = p + 1;
                        return true;
                    }
                }
            }
        }
        return false;
    }
    return false;
}

static bool json_extract_double(const char *start, const char *end,
                                const char *key, double *out_val) {
    char pattern[48];
    int plen = snprintf(pattern, sizeof(pattern), "\"%s\"", key);
    if (plen <= 0 || (size_t)plen >= sizeof(pattern)) return false;

    const char *p = start;
    while (p < end) {
        const char *found = strstr(p, pattern);
        if (!found || found >= end) return false;
        p = found + plen;
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end || *p != ':') continue;
        p++;
        while (p < end && isspace((unsigned char)*p)) p++;
        if (p >= end) return false;

        char *num_end = NULL;
        double val = strtod(p, &num_end);
        if (num_end == p || num_end > end) return false;
        *out_val = val;
        return true;
    }
    return false;
}

static void json_read_float(const char *s, const char *e, const char *key, float *dst) {
    double v = 0.0;
    if (json_extract_double(s, e, key, &v)) {
        *dst = (float)v;
    }
}

static void json_read_int(const char *s, const char *e, const char *key, int *dst) {
    double v = 0.0;
    if (json_extract_double(s, e, key, &v)) {
        *dst = (int)v;
    }
}

bool weather_api_fetch(station_data_t *data) {
    if (!data || !net_wifi_is_connected()) return false;

    char url[320];
    snprintf(url, sizeof(url),
             "http://api.open-meteo.com/v1/forecast?"
             "latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,"
             "precipitation,cloud_cover,wind_speed_10m,wind_direction_10m,weather_code"
             "&timezone=Asia/Bangkok",
             STATION_LAT, STATION_LON);

    s_resp_buf[0] = '\0';
    http_buf_t rx = {
        .buf = s_resp_buf,
        .cap = sizeof(s_resp_buf),
        .len = 0,
    };

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 8000,
        .event_handler = http_event_cb,
        .user_data = &rx,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return false;

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    if (err != ESP_OK || status != 200) {
        ESP_LOGW(TAG, "Open-Meteo HTTP failed (err=%s, status=%d)", esp_err_to_name(err), status);
        return false;
    }

    const char *obj_start = NULL;
    const char *obj_end = NULL;
    if (!find_json_object(s_resp_buf, "current", &obj_start, &obj_end)) {
        ESP_LOGW(TAG, "Missing 'current' object in Open-Meteo response");
        return false;
    }

    json_read_float(obj_start, obj_end, "temperature_2m", &data->outdoor_temp);
    json_read_float(obj_start, obj_end, "relative_humidity_2m", &data->outdoor_hum);
    json_read_float(obj_start, obj_end, "apparent_temperature", &data->feel_temp);
    json_read_float(obj_start, obj_end, "precipitation", &data->rain_mm);
    json_read_float(obj_start, obj_end, "cloud_cover", &data->cloud_cover);
    json_read_float(obj_start, obj_end, "wind_speed_10m", &data->wind_speed);
    json_read_int(obj_start, obj_end, "wind_direction_10m", &data->wind_dir);
    json_read_int(obj_start, obj_end, "weather_code", &data->weather_code);
    return true;
}

const char *weather_code_to_text(int code) {
    switch (code) {
        case 0:  return "Clear sky";
        case 1:  return "Mainly clear";
        case 2:  return "Partly cloudy";
        case 3:  return "Overcast";
        case 45: case 48: return "Foggy";
        case 51: case 53: case 55: return "Drizzle";
        case 56: case 57: return "Freezing drizzle";
        case 61: return "Slight rain";
        case 63: return "Moderate rain";
        case 65: return "Heavy rain";
        case 66: case 67: return "Freezing rain";
        case 71: case 73: case 75: case 77: return "Snow fall";
        case 80: case 81: case 82: return "Rain showers";
        case 85: case 86: return "Snow showers";
        case 95: case 96: case 99: return "Thunderstorm";
        default: return "Unknown";
    }
}
