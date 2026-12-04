#include "board_io.h"
#include "station_config.h"

#include <stdio.h>
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/rtc_io.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/rtc_cntl_reg.h"
#include "soc/soc.h"

static const char *TAG = "board_io";

#define BUZZER_LEDC_MODE    LEDC_LOW_SPEED_MODE
#define BUZZER_LEDC_TIMER   LEDC_TIMER_0
#define BUZZER_LEDC_CHANNEL LEDC_CHANNEL_0
#define BUZZER_LEDC_RES     LEDC_TIMER_10_BIT
#define BUZZER_LEDC_DUTY    512U /* 50% of 1024 */

static bool s_buzzer_ready = false;

void board_disable_brownout(void) {
#if CONFIG_IDF_TARGET_ESP32
    /* Match Arduino sketch: prevents brownout reset during E-Ink refresh spike */
    WRITE_PERI_REG(RTC_CNTL_BROWN_OUT_REG, 0);
#endif
}

static void buzzer_init(void) {
    ledc_timer_config_t timer_cfg = {
        .speed_mode = BUZZER_LEDC_MODE,
        .duty_resolution = BUZZER_LEDC_RES,
        .timer_num = BUZZER_LEDC_TIMER,
        .freq_hz = 2000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    if (ledc_timer_config(&timer_cfg) != ESP_OK) return;

    ledc_channel_config_t ch_cfg = {
        .gpio_num = PIN_BUZZER,
        .speed_mode = BUZZER_LEDC_MODE,
        .channel = BUZZER_LEDC_CHANNEL,
        .timer_sel = BUZZER_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    if (ledc_channel_config(&ch_cfg) != ESP_OK) return;
    ledc_stop(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL, 0);
    s_buzzer_ready = true;
}

static void buzzer_tone(uint32_t freq_hz, uint32_t on_ms, uint32_t off_ms) {
    if (!s_buzzer_ready) return;
    ledc_set_freq(BUZZER_LEDC_MODE, BUZZER_LEDC_TIMER, freq_hz);
    ledc_set_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL, BUZZER_LEDC_DUTY);
    ledc_update_duty(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL);
    vTaskDelay(pdMS_TO_TICKS(on_ms));
    ledc_stop(BUZZER_LEDC_MODE, BUZZER_LEDC_CHANNEL, 0);
    if (off_ms > 0) {
        vTaskDelay(pdMS_TO_TICKS(off_ms));
    }
}

void board_io_init(void) {
    /* Configure LED outputs LOW before releasing deep-sleep pad hold to avoid glitches */
    gpio_config_t led_cfg = {
        .pin_bit_mask = (1ULL << PIN_LED_G) | (1ULL << PIN_LED_R),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&led_cfg);
    gpio_set_level(PIN_LED_G, 0);
    gpio_set_level(PIN_LED_R, 0);
    gpio_hold_dis(PIN_LED_G);
    gpio_hold_dis(PIN_LED_R);

    buzzer_init();

    /* Wake button: active-LOW with internal pull-up (kept across deep sleep via RTC IO) */
    gpio_config_t btn_cfg = {
        .pin_bit_mask = (1ULL << PIN_BTN_WAKE),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&btn_cfg);
    rtc_gpio_pullup_en(PIN_BTN_WAKE);
    rtc_gpio_pulldown_dis(PIN_BTN_WAKE);
}

bool board_woke_from_button(void) {
    return (esp_sleep_get_wakeup_causes() & BIT(ESP_SLEEP_WAKEUP_EXT0)) != 0;
}

void board_set_leds(bool green, bool red) {
    gpio_set_level(PIN_LED_G, green ? 1 : 0);
    gpio_set_level(PIN_LED_R, red ? 1 : 0);
}

void board_beep_ok(void) {
    /* Match Arduino: tone(2000,100) + delay(150) + tone(2500,100) + delay(150) */
    buzzer_tone(2000, 100, 50);
    buzzer_tone(2500, 100, 50);
}

void board_beep_err(void) {
    /* Match Arduino: 3x tone(500,150) + delay(250) */
    for (int i = 0; i < 3; i++) {
        buzzer_tone(500, 150, 100);
    }
}

int board_read_battery_pct(void) {
    adc_unit_t unit = ADC_UNIT_1;
    adc_channel_t chan = ADC_CHANNEL_6;
    if (adc_oneshot_io_to_channel(PIN_BAT_ADC, &unit, &chan) != ESP_OK) {
        ESP_LOGW(TAG, "Invalid battery ADC GPIO");
        return 0;
    }

    adc_oneshot_unit_handle_t adc = NULL;
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = unit,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    if (adc_oneshot_new_unit(&unit_cfg, &adc) != ESP_OK) {
        return 0;
    }

    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    if (adc_oneshot_config_channel(adc, chan, &chan_cfg) != ESP_OK) {
        adc_oneshot_del_unit(adc);
        return 0;
    }

    int raw = 0;
    esp_err_t read_err = adc_oneshot_read(adc, chan, &raw);
    float v_bat = 0.0f;

    if (read_err == ESP_OK) {
        bool calibrated = false;
#if ADC_CALI_SCHEME_LINE_FITTING_SUPPORTED
        adc_cali_handle_t cali = NULL;
        adc_cali_line_fitting_config_t cali_cfg = {
            .unit_id = unit,
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_12,
#if CONFIG_IDF_TARGET_ESP32
            .default_vref = 1100,
#endif
        };
        if (adc_cali_create_scheme_line_fitting(&cali_cfg, &cali) == ESP_OK) {
            int mv = 0;
            if (adc_cali_raw_to_voltage(cali, raw, &mv) == ESP_OK) {
                /* 100k / 100k voltage divider => Vbat = 2 * Vadc */
                v_bat = (mv * 2.0f) / 1000.0f;
                calibrated = true;
            }
            adc_cali_delete_scheme_line_fitting(cali);
        }
#endif
        if (!calibrated) {
            /* Fallback matches Arduino analogRead(BAT_ADC) * 6.6F / 4095.0F */
            v_bat = (float)raw * 6.6f / 4095.0f;
        }
    }

    adc_oneshot_del_unit(adc);

    int pct = (int)((v_bat - 3.2f) * 100.0f);
    if (pct > 100) pct = 100;
    if (pct < 0)   pct = 0;
    return pct;
}

void board_enter_deep_sleep(uint64_t sleep_us) {
    ESP_LOGI(TAG, "Entering deep sleep for %llu minutes",
             (unsigned long long)(sleep_us / (60ULL * 1000000ULL)));
    fflush(stdout);

    board_set_leds(false, false);
    esp_sleep_enable_timer_wakeup(sleep_us);
    esp_sleep_enable_ext0_wakeup(PIN_BTN_WAKE, 0);

    gpio_hold_en(PIN_LED_G);
    gpio_hold_en(PIN_LED_R);
    gpio_deep_sleep_hold_en();

    vTaskDelay(pdMS_TO_TICKS(50));
    esp_deep_sleep_start();
}
