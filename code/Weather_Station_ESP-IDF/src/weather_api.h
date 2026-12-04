#pragma once

#include <stdbool.h>
#include "station_types.h"

bool weather_api_fetch(station_data_t *data);
const char *weather_code_to_text(int code);
