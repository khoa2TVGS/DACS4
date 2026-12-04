#pragma once

#include <stdbool.h>
#include "esp_err.h"

esp_err_t bme280_init(void);
bool bme280_read(float *temp_c, float *hum_pct, float *press_hpa);
void bme280_deinit(void);
