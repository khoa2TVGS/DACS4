#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* Logical landscape dimensions (matching GxEPD2_290_BS with setRotation(1)) */
#define EPD_WIDTH   296
#define EPD_HEIGHT  128

#define EPD_COLOR_BLACK 0
#define EPD_COLOR_WHITE 1

esp_err_t epd_init(void);
void epd_fill_screen(uint8_t color);
void epd_set_pixel(int x, int y, uint8_t color);
void epd_draw_hline(int x, int y, int w, uint8_t color);
void epd_draw_vline(int x, int y, int h, uint8_t color);
void epd_draw_rect(int x, int y, int w, int h, uint8_t color);
void epd_draw_text(int x, int y, const char *str, uint8_t scale, uint8_t color);
int  epd_text_width(const char *str, uint8_t scale);

esp_err_t epd_refresh_full(void);
void epd_power_off(void);
