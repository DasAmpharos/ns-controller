// Bluetooth Classic HID host on the Pico W / Pico 2 W radio: pairs with a controller in Switch mode (an 8BitDo,
// or a real Pro Controller) and makes its input available to the main loop. Boards without the radio get stubs.
//
// - Core 1 owns the wireless chip: cyw43_arch_init(), BTstack (poll mode) and the LED all run there, so the USB
//   side on core 0 never waits for the radio. Core 0 reads core 1's latest state through a seqlock (bt_shared.h)
//   and hands it requests (pair, forget, LED) through flags; core 1's log lines reach the link via log.c's queue.
// - Paired controllers are remembered in flash (link keys) and reconnect on their own when switched on: the Pico
//   stays connectable and accepts incoming connections only from controllers it has paired with. Writing a link
//   key pauses core 0 for tens of milliseconds (flash writes stop both cores).
// - Pairing: a window during which the Pico searches for any device whose Class of Device says gamepad or joystick
//   (or whose name is "Pro Controller") and connects to the first one found. Opened by bt_host_pair() (BOOTSEL
//   hold, `nsctl pair`) and automatically for BT_AUTO_PAIR_S after boot while nothing is paired yet.
// - One controller at a time. While connected: a line per press/release, the controller's device info and stick
//   calibration once, reconnect timing, and report timing every 10 s (rate, gaps, longest Bluetooth poll).
// - If core 1 stops for longer than GAMEPAD_STALE_US, core 0 treats the controller's input as neutral.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "procon.h"

#define BT_PAIR_DEFAULT_S 60
#define BT_AUTO_PAIR_S 60

// Everything below is called from core 0.
bool bt_host_init(void);  // start core 1 (radio + BTstack); false on boards without Bluetooth
void bt_host_task(uint64_t now_us);  // every loop: take core 1's latest state, forward its log lines

bool bt_host_pair(uint8_t seconds);  // open (or, with 0, close) a pairing window; false without Bluetooth
bool bt_host_forget(void);  // drop the connection and every stored link key; false without Bluetooth

bool bt_host_connected(void);
bool bt_host_pairing(void);
procon_input_t bt_host_input(void);  // neutral when no controller is connected

void bt_host_set_led(bool on);  // on the Pico W the LED hangs off the wireless chip, so core 1 drives it

// Park core 1 around something that stops flash access (reading BOOTSEL); it runs from flash too. False if it
// couldn't be parked right now (not started yet, or busy writing flash): skip the access. True without Bluetooth.
bool bt_host_pause(void);
void bt_host_resume(void);
