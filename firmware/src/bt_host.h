// Bluetooth Classic HID host on the Pico W / Pico 2 W radio: pairs with a controller in Switch mode (an 8BitDo,
// or a real Pro Controller) and makes its input available to the main loop. Boards without the radio get stubs.
//
// - Paired controllers are remembered in flash (link keys) and reconnect on their own when switched on: the Pico
//   stays connectable and accepts incoming connections only from controllers it has paired with.
// - Pairing: a window during which the Pico searches for any device whose Class of Device says gamepad or joystick
//   and connects to the first one found. Opened by bt_host_pair() (BOOTSEL hold, `nsctl pair`) and automatically
//   for BT_AUTO_PAIR_S after boot while nothing is paired yet.
// - One controller at a time. All BTstack callbacks run inside bt_host_task() (cyw43_arch_poll, poll mode), on the
//   main loop, so they share its state and log buffer without locks.
// - While connected: a line per press/release, and report timing every 10 s (rate, longest gap between reports).
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "procon.h"

#define BT_PAIR_DEFAULT_S 60
#define BT_AUTO_PAIR_S 60

bool bt_host_init(void);  // after cyw43_arch_init(); false on boards without Bluetooth
void bt_host_task(uint64_t now_us);

bool bt_host_pair(uint8_t seconds);  // open (or, with 0, close) a pairing window; false without Bluetooth
bool bt_host_forget(void);  // drop the connection and every stored link key; false without Bluetooth

bool bt_host_connected(void);
bool bt_host_pairing(void);
procon_input_t bt_host_input(void);  // neutral when no controller is connected
