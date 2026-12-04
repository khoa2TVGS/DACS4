#include "influxdb.h"
#include "net_wifi.h"
#include "station_config.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"

static const char *TAG = "influxdb";

#define PAYLOAD_BUF_SIZE 768
#define ERR_RESP_BUF_SIZE 256

static char s_payload[PAYLOAD_BUF_SIZE];
static char s_err_resp[ERR_RESP_BUF_SIZE];

typedef struct {
    char  *buf;
    size_t cap;
    size_t len;
} buf_writer_t;

static void writer_append(buf_writer_t *w, const char *str) {
    if (!str || w->len + 1 >= w->cap) return;
    int n = snprintf(w->buf + w->len, w->cap - w->len, "%s", str);
    if (n > 0) {
        size_t added = (size_t)n;
        w->len += (added < w->cap - w->len) ? added : (w->cap - w->len - 1);
    }
}

static void writer_append_escaped_tag(buf_writer_t *w, const char *str) {
    if (!str) return;
    for (; *str && w->len + 2 < w->cap; str++) {
        if (*str == '\\' || *str == ' ' || *str == ',' || *str == '=') {
            w->buf[w->len++] = '\\';
        }
        w->buf[w->len++] = *str;
    }
    w->buf[w->len] = '\0';
}

static void append_float_field(buf_writer_t *w, bool *has_fields,
                               const char *name, float value, int decimals) {
    if (isnan(value) || isinf(value)) return;
    if (*has_fields) writer_append(w, ",");
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s=%.*f", name, decimals, (double)value);
    writer_append(w, tmp);
    *has_fields = true;
}

static void append_int_field(buf_writer_t *w, bool *has_fields,
                             const char *name, long value) {
    if (*has_fields) writer_append(w, ",");
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s=%ldi", name, value);
    writer_append(w, tmp);
    *has_fields = true;
}

static void append_bool_field(buf_writer_t *w, bool *has_fields,
                              const char *name, bool value) {
    if (*has_fields) writer_append(w, ",");
    char tmp[64];
    snprintf(tmp, sizeof(tmp), "%s=%s", name, value ? "true" : "false");
    writer_append(w, tmp);
    *has_fields = true;
}

static esp_err_t influx_http_cb(esp_http_client_event_t *evt) {
    buf_writer_t *dst = (buf_writer_t *)evt->user_data;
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

bool influxdb_is_configured(void) {
    return strlen(STATION_INFLUXDB_URL) > 8 &&
           strstr(STATION_INFLUXDB_URL, "YOUR_") == NULL &&
           strlen(STATION_INFLUXDB_TOKEN) > 8 &&
           strstr(STATION_INFLUXDB_TOKEN, "YOUR_") == NULL;
}

bool influxdb_send(const station_data_t *data) {
    if (!data) return false;
    if (!influxdb_is_configured()) {
        ESP_LOGI(TAG, "URL/Token not configured, skipping");
        return false;
    }
    if (!net_wifi_is_connected()) {
        ESP_LOGW(TAG, "WiFi not connected");
        return false;
    }

    s_payload[0] = '\0';
    buf_writer_t pw = { .buf = s_payload, .cap = sizeof(s_payload), .len = 0 };

    writer_append(&pw, "weather_station,device=");
    writer_append_escaped_tag(&pw, STATION_DEVICE_ID);
    writer_append(&pw, ",location=");
    writer_append_escaped_tag(&pw, STATION_DEVICE_LOCATION);
    writer_append(&pw, " ");

    bool has_fields = false;
    append_float_field(&pw, &has_fields, "outdoor_temp", data->outdoor_temp, 2);
    append_float_field(&pw, &has_fields, "outdoor_humidity", data->outdoor_hum, 1);
    append_float_field(&pw, &has_fields, "apparent_temp", data->feel_temp, 2);
    append_float_field(&pw, &has_fields, "rain_mm", data->rain_mm, 2);
    append_float_field(&pw, &has_fields, "cloud_cover", data->cloud_cover, 1);
    append_float_field(&pw, &has_fields, "wind_speed", data->wind_speed, 2);
    append_int_field(&pw, &has_fields, "wind_direction", data->wind_dir);
    append_int_field(&pw, &has_fields, "weather_code", data->weather_code);
    append_float_field(&pw, &has_fields, "indoor_temp", data->indoor_temp, 2);
    append_float_field(&pw, &has_fields, "indoor_humidity", data->indoor_hum, 1);
    append_float_field(&pw, &has_fields, "pressure_hpa", data->indoor_press_hpa, 2);
    append_int_field(&pw, &has_fields, "battery_pct", data->battery_pct);
    append_int_field(&pw, &has_fields, "wifi_rssi", data->wifi_rssi);
    append_int_field(&pw, &has_fields, "boot_count", data->boot_count);
    append_bool_field(&pw, &has_fields, "wake_button", data->btn_wake);
    append_bool_field(&pw, &has_fields, "data_ok", data->data_ok);

    if (!has_fields) {
        ESP_LOGW(TAG, "No valid fields to send");
        return false;
    }

    time_t now = time(NULL);
    if (now > 1700000000) {
        char ts[24];
        snprintf(ts, sizeof(ts), " %lld", (long long)now);
        writer_append(&pw, ts);
    }

    char url[256];
    if (strlen(STATION_INFLUXDB_ORG) > 0) {
        snprintf(url, sizeof(url), "%s/api/v2/write?bucket=%s&precision=s&org=%s",
                 STATION_INFLUXDB_URL, STATION_INFLUXDB_BUCKET, STATION_INFLUXDB_ORG);
    } else {
        snprintf(url, sizeof(url), "%s/api/v2/write?bucket=%s&precision=s",
                 STATION_INFLUXDB_URL, STATION_INFLUXDB_BUCKET);
    }

    char auth_hdr[192];
    snprintf(auth_hdr, sizeof(auth_hdr), "Token %s", STATION_INFLUXDB_TOKEN);

    s_err_resp[0] = '\0';
    buf_writer_t rw = { .buf = s_err_resp, .cap = sizeof(s_err_resp), .len = 0 };

    esp_http_client_config_t cfg = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 5000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .event_handler = influx_http_cb,
        .user_data = &rw,
    };

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) return false;

    esp_http_client_set_header(client, "Authorization", auth_hdr);
    esp_http_client_set_header(client, "Content-Type", "text/plain; charset=utf-8");
    esp_http_client_set_header(client, "Connection", "close");
    esp_http_client_set_post_field(client, s_payload, (int)pw.len);

    ESP_LOGI(TAG, "Payload: %s", s_payload);

    esp_err_t err = esp_http_client_perform(client);
    int status = esp_http_client_get_status_code(client);
    esp_http_client_cleanup(client);

    ESP_LOGI(TAG, "HTTP %d (err=%s)", status, esp_err_to_name(err));
    if (err != ESP_OK || status < 200 || status >= 300) {
        if (rw.len > 0) {
            ESP_LOGW(TAG, "Error body: %s", s_err_resp);
        }
        return false;
    }
    return true;
}
