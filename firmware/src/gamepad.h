// A Bluetooth controller in Switch mode (8BitDo, or a real Pro Controller) seen from the host side:
// parse its input reports, drive its setup subcommands, and merge its input with the brain's.
//
// Hardware-free, like procon.c: bt_host.c feeds it reports and sends the output reports it asks for.
// Host-tested in test/test_gamepad.c.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "procon.h"

#define GAMEPAD_OUT_MAX 49  // output report 0x01 without its ID: counter, rumble[8], subcommand, args
#define GAMEPAD_STALE_US 500000  // full-mode reports stop for this long: treat the controller as gone
#define GAMEPAD_STICK_DEADZONE 0x100  // a stick this far off centre beats the brain's stick

// Report timing since the last gamepad_take_window(): how steadily the controller's reports arrive.
typedef struct {
    uint32_t reports;  // input reports parsed
    uint32_t simple;  // ...of which simple 0x3F reports
    uint32_t gap_min_us;  // between consecutive input reports (0 with fewer than two)
    uint32_t gap_max_us;
} gamepad_window_t;

typedef struct {
    bool connected;
    bool full_mode;  // 0x30 reports seen (they stream every ~15 ms; 0x3F reports come only on change)
    procon_input_t input;
    uint64_t last_report_us;

    uint8_t setup_step;  // index into the setup subcommand list
    uint8_t setup_tries;
    uint64_t setup_sent_us;
    uint8_t counter;  // output report packet counter, 0..15

    gamepad_window_t window;
    bool have_report;  // an input report arrived since connecting (so the next one has a gap)
} gamepad_t;

// Class of Device of a gamepad or joystick (major class peripheral, minor gamepad/joystick).
bool gamepad_cod_matches(uint32_t cod);

// Parse one input report (buf[0] = report ID: 0x30 / 0x21 full, 0x3F simple). False if it isn't one.
bool gamepad_parse_report(const uint8_t *buf, size_t len, procon_input_t *out);

void gamepad_connected(gamepad_t *pad, uint64_t now_us);
void gamepad_disconnected(gamepad_t *pad);
void gamepad_on_report(gamepad_t *pad, const uint8_t *buf, size_t len, uint64_t now_us);

// Next output report to send (report ID 0x01, `out` holds the bytes after the ID); 0 when nothing is due.
// Also expires a controller that has gone quiet in full mode.
size_t gamepad_poll(gamepad_t *pad, uint64_t now_us, uint8_t out[GAMEPAD_OUT_MAX]);

// The report gamepad_poll() returned couldn't be queued (link not ready yet): don't count it as a try.
void gamepad_send_failed(gamepad_t *pad);

// Report timing since the previous call (or the connection), then start a new window.
gamepad_window_t gamepad_take_window(gamepad_t *pad);

// The controller's input, neutral when it isn't connected.
procon_input_t gamepad_input(const gamepad_t *pad);

// What the Switch sees: the brain's state with the controller's on top (buttons ORed, a deflected stick wins).
// Applies during macros too: a macro's own presses still land on time, the controller only adds to them.
procon_input_t gamepad_merge(const procon_input_t *brain, const procon_input_t *pad);

// A stick far enough off centre to override the brain's (outside GAMEPAD_STICK_DEADZONE).
bool gamepad_stick_deflected(uint16_t x, uint16_t y);
