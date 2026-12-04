#pragma once

#include <stdbool.h>
#include <stdint.h>

void board_disable_brownout(void);
void board_io_init(void);
bool board_woke_from_button(void);
void board_set_leds(bool green, bool red);
void board_beep_ok(void);
void board_beep_err(void);
int  board_read_battery_pct(void);
void board_enter_deep_sleep(uint64_t sleep_us) __attribute__((__noreturn__));
