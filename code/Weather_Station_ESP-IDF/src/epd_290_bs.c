#include "epd_290_bs.h"
#include "font5x7.h"
#include "station_config.h"

#include <string.h>
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "epd_290_bs";

/* Native panel geometry: 128 cols x 296 rows (SSD1680 / DEPG0290BS) */
#define EPD_NATIVE_W   128
#define EPD_NATIVE_H   296
#define EPD_ROW_BYTES  (EPD_NATIVE_W / 8)
#define EPD_FB_SIZE    (EPD_ROW_BYTES * EPD_NATIVE_H) /* 4736 bytes */

#define EPD_BUSY_TIMEOUT_MS 10000

static spi_device_handle_t s_spi = NULL;
static uint8_t s_fb[EPD_FB_SIZE];
static bool s_ready = false;

static void epd_wait_busy(void) {
    int elapsed_ms = 0;
    while (gpio_get_level(PIN_EPD_BUSY) != 0 && elapsed_ms < EPD_BUSY_TIMEOUT_MS) {
        vTaskDelay(pdMS_TO_TICKS(10));
        elapsed_ms += 10;
    }
    if (elapsed_ms >= EPD_BUSY_TIMEOUT_MS) {
        ESP_LOGW(TAG, "BUSY timeout");
    }
}

static void epd_write_cmd(uint8_t cmd) {
    gpio_set_level(PIN_EPD_DC, 0);
    spi_transaction_t t = {
        .length = 8,
        .flags = SPI_TRANS_USE_TXDATA,
        .tx_data = { cmd },
    };
    spi_device_polling_transmit(s_spi, &t);
}

static void epd_write_data(const uint8_t *data, size_t len) {
    if (len == 0) return;
    gpio_set_level(PIN_EPD_DC, 1);
    spi_transaction_t t = {
        .length = len * 8,
        .tx_buffer = data,
    };
    spi_device_polling_transmit(s_spi, &t);
}

static void epd_write_data_byte(uint8_t val) {
    gpio_set_level(PIN_EPD_DC, 1);
    spi_transaction_t t = {
        .length = 8,
        .flags = SPI_TRANS_USE_TXDATA,
        .tx_data = { val },
    };
    spi_device_polling_transmit(s_spi, &t);
}

static void epd_hw_reset(void) {
    gpio_set_level(PIN_EPD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_EPD_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(PIN_EPD_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
    epd_wait_busy();
}

static void epd_init_controller(void) {
    epd_hw_reset();

    /* Software reset */
    epd_write_cmd(0x12);
    vTaskDelay(pdMS_TO_TICKS(10));
    epd_wait_busy();

    /* Driver output control: 296 lines (0x0127), GD=0, SM=0, TB=0 */
    const uint8_t drv_out[3] = { 0x27, 0x01, 0x00 };
    epd_write_cmd(0x01);
    epd_write_data(drv_out, sizeof(drv_out));

    /* Data entry mode: X increment, Y increment */
    epd_write_cmd(0x11);
    epd_write_data_byte(0x03);

    /* RAM X address range: 0x00 .. 0x0F (16 bytes = 128 px) */
    const uint8_t x_win[2] = { 0x00, 0x0F };
    epd_write_cmd(0x44);
    epd_write_data(x_win, sizeof(x_win));

    /* RAM Y address range: 0x0000 .. 0x0127 (296 rows) */
    const uint8_t y_win[4] = { 0x00, 0x00, 0x27, 0x01 };
    epd_write_cmd(0x45);
    epd_write_data(y_win, sizeof(y_win));

    /* Border waveform control (GxEPD2_290_BS) */
    epd_write_cmd(0x3C);
    epd_write_data_byte(0x05);

    /* Display update control 1: normal RAM, S8..S167 source output */
    const uint8_t upd_ctrl1[2] = { 0x00, 0x80 };
    epd_write_cmd(0x21);
    epd_write_data(upd_ctrl1, sizeof(upd_ctrl1));

    /* Built-in temperature sensor */
    epd_write_cmd(0x18);
    epd_write_data_byte(0x80);

    /* Reset RAM counters to (0, 0) */
    epd_write_cmd(0x4E);
    epd_write_data_byte(0x00);
    const uint8_t y_cnt[2] = { 0x00, 0x00 };
    epd_write_cmd(0x4F);
    epd_write_data(y_cnt, sizeof(y_cnt));

    epd_wait_busy();
}

esp_err_t epd_init(void) {
    gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << PIN_EPD_DC) | (1ULL << PIN_EPD_RST),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t err = gpio_config(&out_cfg);
    if (err != ESP_OK) return err;

    gpio_config_t in_cfg = {
        .pin_bit_mask = (1ULL << PIN_EPD_BUSY),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    err = gpio_config(&in_cfg);
    if (err != ESP_OK) return err;

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = PIN_EPD_MOSI,
        .miso_io_num = -1,
        .sclk_io_num = PIN_EPD_SCLK,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = EPD_FB_SIZE,
    };
    err = spi_bus_initialize(SPI3_HOST, &bus_cfg, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI bus init failed: %s", esp_err_to_name(err));
        return err;
    }

    spi_device_interface_config_t dev_cfg = {
        .mode = 0,
        .clock_speed_hz = 4 * 1000 * 1000, /* 4 MHz matches GxEPD2 default */
        .spics_io_num = PIN_EPD_CS,
        .queue_size = 1,
    };
    err = spi_bus_add_device(SPI3_HOST, &dev_cfg, &s_spi);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "SPI add device failed: %s", esp_err_to_name(err));
        return err;
    }

    epd_fill_screen(EPD_COLOR_WHITE);
    epd_init_controller();
    s_ready = true;
    return ESP_OK;
}

void epd_fill_screen(uint8_t color) {
    memset(s_fb, color == EPD_COLOR_WHITE ? 0xFF : 0x00, sizeof(s_fb));
}

void epd_set_pixel(int x, int y, uint8_t color) {
    if (x < 0 || x >= EPD_WIDTH || y < 0 || y >= EPD_HEIGHT) return;

    /* Rotation 1 (90 deg CW): matches Adafruit_GFX / GxEPD2_BW setRotation(1) */
    int nx = (EPD_NATIVE_W - 1) - y;
    int ny = x;

    size_t idx = (size_t)ny * EPD_ROW_BYTES + (size_t)(nx >> 3);
    uint8_t mask = (uint8_t)(0x80U >> (nx & 7));
    if (color == EPD_COLOR_WHITE) {
        s_fb[idx] |= mask;
    } else {
        s_fb[idx] &= (uint8_t)(~mask);
    }
}

void epd_draw_hline(int x, int y, int w, uint8_t color) {
    for (int i = 0; i < w; i++) {
        epd_set_pixel(x + i, y, color);
    }
}

void epd_draw_vline(int x, int y, int h, uint8_t color) {
    for (int i = 0; i < h; i++) {
        epd_set_pixel(x, y + i, color);
    }
}

void epd_draw_rect(int x, int y, int w, int h, uint8_t color) {
    if (w <= 0 || h <= 0) return;
    epd_draw_hline(x, y, w, color);
    epd_draw_hline(x, y + h - 1, w, color);
    epd_draw_vline(x, y, h, color);
    epd_draw_vline(x + w - 1, y, h, color);
}

static void draw_char(int x, int y, char ch, uint8_t scale, uint8_t color) {
    if (scale == 0) return;
    unsigned char uc = (unsigned char)ch;
    if (uc < 0x20 || uc > 0x7E) uc = '?';
    const uint8_t *glyph = FONT5X7[uc - 0x20];

    for (int col = 0; col < 5; col++) {
        uint8_t bits = glyph[col];
        for (int row = 0; row < 7; row++) {
            if (bits & (1U << row)) {
                for (int dx = 0; dx < (int)scale; dx++) {
                    for (int dy = 0; dy < (int)scale; dy++) {
                        epd_set_pixel(x + col * (int)scale + dx,
                                      y + row * (int)scale + dy, color);
                    }
                }
            }
        }
    }
}

void epd_draw_text(int x, int y, const char *str, uint8_t scale, uint8_t color) {
    if (!str || scale == 0) return;
    int cx = x;
    int step = 6 * (int)scale;
    while (*str) {
        draw_char(cx, y, *str, scale, color);
        cx += step;
        str++;
    }
}

int epd_text_width(const char *str, uint8_t scale) {
    if (!str || !*str || scale == 0) return 0;
    size_t n = strlen(str);
    /* Matches Adafruit GFX getTextBounds: 6*scale per char minus 1*scale trailing gap */
    return (int)(n * 6U * scale - scale);
}

esp_err_t epd_refresh_full(void) {
    if (!s_ready) return ESP_ERR_INVALID_STATE;

    const uint8_t y_zero[2] = { 0x00, 0x00 };

    /* Write current B/W RAM (0x24) */
    epd_write_cmd(0x4E);
    epd_write_data_byte(0x00);
    epd_write_cmd(0x4F);
    epd_write_data(y_zero, sizeof(y_zero));
    epd_write_cmd(0x24);
    epd_write_data(s_fb, sizeof(s_fb));

    /* Sync previous/red RAM (0x26) for clean full waveform */
    epd_write_cmd(0x4E);
    epd_write_data_byte(0x00);
    epd_write_cmd(0x4F);
    epd_write_data(y_zero, sizeof(y_zero));
    epd_write_cmd(0x26);
    epd_write_data(s_fb, sizeof(s_fb));

    /* Full display update sequence (0xF7) + master activation (0x20) */
    epd_write_cmd(0x22);
    epd_write_data_byte(0xF7);
    epd_write_cmd(0x20);
    epd_wait_busy();
    return ESP_OK;
}

void epd_power_off(void) {
    if (!s_ready) return;
    /* Power off analog/clock (GxEPD2_290_BS::_PowerOff) then deep sleep mode 1 */
    epd_write_cmd(0x22);
    epd_write_data_byte(0x83);
    epd_write_cmd(0x20);
    epd_wait_busy();

    epd_write_cmd(0x10);
    epd_write_data_byte(0x01);
    s_ready = false;
}
