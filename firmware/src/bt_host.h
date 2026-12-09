// Bluetooth HID host on core 1 (NS_BT_HOST builds): pairs with a Switch Pro Controller (or an 8BitDo in Switch
// mode), runs the Pro Controller handshake, and publishes its input for core 0 through the seqlock in bt_shared.h.
// Core 0 never touches the CYW43; everything here other than the accessors below runs on core 1.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "bt_shared.h"

// Core 0: launch core 1 (BTstack + CYW43). Call once, after the log sink is set up.
void bt_host_start(void);

// Core 0: true once core 1 can be locked out (needed around bootsel_pressed(), which stops flash access).
bool bt_core1_lockout_ready(void);

// Core 0: latest published state (consistent copy), core-1 loop heartbeat, and the LED the CYW43 should show.
void bt_state_snapshot(bt_state_t *out);
uint32_t bt_core1_heartbeat(void);
void bt_host_set_led(bool on);

// Core 0: ask core 1 for pair mode (inquiry for a gamepad) for the next 60 s.
void bt_request_pair(void);

const char *bt_phase_name(uint8_t phase);
