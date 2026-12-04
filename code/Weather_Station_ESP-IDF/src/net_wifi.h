#pragma once

#include <stdbool.h>
#include <stddef.h>

bool net_wifi_connect(void);
bool net_wifi_is_connected(void);
int  net_wifi_get_rssi(void);
void net_wifi_disconnect(void);

void net_ntp_sync(char *time_str, size_t time_sz, char *date_str, size_t date_sz);
