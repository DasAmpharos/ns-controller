// Talking to a real Switch Pro Controller over Bluetooth HID: building subcommand output reports, decoding
// input reports and subcommand replies, decoding stick calibration. Layouts per dekuNukem's
// Nintendo_Switch_Reverse_Engineering notes (bluetooth_hid_notes.md, spi_flash_notes.md).
//
// Hardware-free: no Pico SDK or BTstack includes, so it builds and runs in host unit tests.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "procon.h"

#define BT_PROCON_SUBCMD_MAX_ARGS 38  // output report 0x01 is 49 bytes with its ID: ID, counter, rumble x8, subcommand, args

// Output report 0x01 payload, WITHOUT the leading report ID byte (BTstack's hid_host_send_report adds the 0xA2
// header and the report ID itself): counter (low nibble), neutral rumble (8 bytes), subcommand id, args.
// `out` needs 10 + 1 + n bytes. Returns the length written, 0 when `n` is too large.
size_t bt_procon_build_subcmd(uint8_t counter, uint8_t id, const uint8_t *args, size_t n, uint8_t *out);

// Decode a 0x30 / 0x21 input report (optionally with the 0xA1 HIDP header BTstack leaves on interrupt data) into
// buttons and 12-bit sticks. `battery` (may be NULL) gets the high nibble of byte 2. False for anything else or short.
bool bt_procon_parse_input(const uint8_t *r, size_t n, procon_input_t *out, uint8_t *battery);

// Pick the subcommand reply out of a 0x21 report: id, and the data that follows the ack/id bytes (pointing into `r`;
// `*len` is the number of bytes up to the end of the report). Returns the ack byte as `*ack` (may be NULL). False for
// anything other than a 0x21 report.
bool bt_procon_subcmd_reply(const uint8_t *r, size_t n, uint8_t *id, uint8_t *ack, const uint8_t **data, size_t *len);

typedef struct {
    uint16_t x_center, y_center;
    uint16_t x_above, y_above;  // travel from centre to the maximum
    uint16_t x_below, y_below;  // travel from centre to the minimum
} stick_cal_t;

// Decode the 9-byte calibration block of one stick (factory 0x603D/0x6046, user 0x8012/0x801D). The left stick
// stores max-above, centre, min-below; the right stick stores centre, min-below, max-above.
void bt_procon_parse_stick_cal(const uint8_t cal[9], bool left, stick_cal_t *out);
