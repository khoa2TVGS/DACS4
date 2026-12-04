#include "net_wifi.h"
#include "station_config.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "nvs_flash.h"
#include "sdkconfig.h"

static const char *TAG = "net_wifi";

#define WIFI_CONNECTED_BIT BIT0

static EventGroupHandle_t s_wifi_events = NULL;
static esp_netif_t *s_sta_netif = NULL;
static esp_event_handler_instance_t s_wifi_handler = NULL;
static esp_event_handler_instance_t s_ip_handler = NULL;
static bool s_connected = false;
static bool s_stopping = false;
static bool s_wifi_initialized = false;

static void wifi_event_cb(void *arg, esp_event_base_t base, int32_t id, void *data) {
    (void)arg;
    (void)data;

    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        s_connected = false;
        if (!s_stopping) {
            esp_wifi_connect();
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_connected = true;
        if (s_wifi_events) {
            xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
        }
    }
}

bool net_wifi_connect(void) {
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "NVS init failed: %s", esp_err_to_name(err));
        return false;
    }

    err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;

    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) return false;

    if (!s_sta_netif) {
        s_sta_netif = esp_netif_create_default_wifi_sta();
    }
    if (!s_wifi_events) {
        s_wifi_events = xEventGroupCreate();
    }
    if (!s_sta_netif || !s_wifi_events) return false;

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&init_cfg) != ESP_OK) return false;
    s_wifi_initialized = true;
    s_stopping = false;
    s_connected = false;
    xEventGroupClearBits(s_wifi_events, WIFI_CONNECTED_BIT);

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_cb, NULL, &s_wifi_handler));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_cb, NULL, &s_ip_handler));

    wifi_config_t wifi_cfg = { 0 };
    snprintf((char *)wifi_cfg.sta.ssid, sizeof(wifi_cfg.sta.ssid), "%s", STATION_WIFI_SSID);
    snprintf((char *)wifi_cfg.sta.password, sizeof(wifi_cfg.sta.password), "%s", STATION_WIFI_PASS);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg));
    ESP_ERROR_CHECK(esp_wifi_start());

    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_events,
        WIFI_CONNECTED_BIT,
        pdFALSE,
        pdFALSE,
        pdMS_TO_TICKS(STATION_WIFI_CONNECT_TIMEOUT_MS));

    bool ok = (bits & WIFI_CONNECTED_BIT) != 0;
    ESP_LOGI(TAG, "%s", ok ? "[WiFi] OK" : "[WiFi] FAIL");
    return ok;
}

bool net_wifi_is_connected(void) {
    return s_connected;
}

int net_wifi_get_rssi(void) {
    if (!s_connected) return -100;
    wifi_ap_record_t ap = { 0 };
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        return ap.rssi;
    }
    return -100;
}

void net_wifi_disconnect(void) {
    s_stopping = true;
    s_connected = false;

    if (s_wifi_handler) {
        esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, s_wifi_handler);
        s_wifi_handler = NULL;
    }
    if (s_ip_handler) {
        esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, s_ip_handler);
        s_ip_handler = NULL;
    }
    if (s_wifi_initialized) {
        esp_wifi_disconnect();
        esp_wifi_stop();
        esp_wifi_deinit();
        s_wifi_initialized = false;
    }
}

void net_ntp_sync(char *time_str, size_t time_sz, char *date_str, size_t date_sz) {
    setenv("TZ", STATION_TZ_POSIX, 1);
    tzset();

#if CONFIG_LWIP_SNTP_MAX_SERVERS >= 2
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG_MULTIPLE(
        2, ESP_SNTP_SERVER_LIST(STATION_NTP_SERVER_1, STATION_NTP_SERVER_2));
#else
    esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG(STATION_NTP_SERVER_1);
#endif

    if (esp_netif_sntp_init(&cfg) == ESP_OK) {
        (void)esp_netif_sntp_sync_wait(pdMS_TO_TICKS(STATION_NTP_TIMEOUT_MS));
        esp_netif_sntp_deinit();
    }

    time_t now = time(NULL);
    if (now > 1700000000) {
        struct tm t = { 0 };
        localtime_r(&now, &t);
        strftime(time_str, time_sz, "%H:%M", &t);

        static const char *dow[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
        int wday = (t.tm_wday >= 0 && t.tm_wday < 7) ? t.tm_wday : 0;
        snprintf(date_str, date_sz, "%s %d-%d-%d",
                 dow[wday], t.tm_mday, t.tm_mon + 1, t.tm_year + 1900);
    } else {
        snprintf(time_str, time_sz, "--:--");
        if (date_sz > 0) date_str[0] = '\0';
    }
}
