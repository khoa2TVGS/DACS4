#pragma once

#include <stdbool.h>
#include "station_types.h"

bool influxdb_is_configured(void);
bool influxdb_send(const station_data_t *data);
