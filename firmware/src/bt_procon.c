#include "bt_procon.h"

#include <string.h>

static const uint8_t NEUTRAL_RUMBLE[8] = {0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};

size_t bt_procon_build_subcmd(uint8_t counter, uint8_t id, const uint8_t *args, size_t n, uint8_t *out) {
    if (n > BT_PROCON_SUBCMD_MAX_ARGS) {
        return 0;
    }
    out[0] = counter & 0x0f;
    memcpy(out + 1, NEUTRAL_RUMBLE, sizeof(NEUTRAL_RUMBLE));
    out[9] = id;
    if (n) {
        memcpy(out + 10, args, n);
    }
    return 10 + n;
}

static uint16_t unpack_lo(const uint8_t b[3]) {
    return (uint16_t)(b[0] | ((b[1] & 0x0f) << 8));
}

static uint16_t unpack_hi(const uint8_t b[3]) {
    return (uint16_t)((b[1] >> 4) | (b[2] << 4));
}

// Strip the HIDP DATA|INPUT header (0xA1) when present; 0xA1 is not a valid Pro Controller report ID.
static const uint8_t *strip_header(const uint8_t *r, size_t *n) {
    if (*n > 0 && r[0] == 0xa1) {
        (*n)--;
        return r + 1;
    }
    return r;
}

bool bt_procon_parse_input(const uint8_t *r, size_t n, procon_input_t *out, uint8_t *battery) {
    r = strip_header(r, &n);
    if (n < 12 || (r[0] != 0x30 && r[0] != 0x21)) {
        return false;
    }
    if (battery) {
        *battery = r[2] >> 4;
    }
    out->buttons = (uint32_t)r[3] | ((uint32_t)r[4] << 8) | ((uint32_t)r[5] << 16);
    out->lx = unpack_lo(r + 6);
    out->ly = unpack_hi(r + 6);
    out->rx = unpack_lo(r + 9);
    out->ry = unpack_hi(r + 9);
    return true;
}

bool bt_procon_subcmd_reply(const uint8_t *r, size_t n, uint8_t *id, uint8_t *ack, const uint8_t **data, size_t *len) {
    r = strip_header(r, &n);
    if (n < 15 || r[0] != 0x21) {
        return false;
    }
    if (ack) {
        *ack = r[13];
    }
    *id = r[14];
    *data = r + 15;
    *len = n - 15;
    return true;
}

void bt_procon_parse_stick_cal(const uint8_t cal[9], bool left, stick_cal_t *out) {
    uint16_t a_x = unpack_lo(cal), a_y = unpack_hi(cal);
    uint16_t b_x = unpack_lo(cal + 3), b_y = unpack_hi(cal + 3);
    uint16_t c_x = unpack_lo(cal + 6), c_y = unpack_hi(cal + 6);
    if (left) {  // max above, centre, min below
        out->x_above = a_x;
        out->y_above = a_y;
        out->x_center = b_x;
        out->y_center = b_y;
        out->x_below = c_x;
        out->y_below = c_y;
    } else {  // centre, min below, max above
        out->x_center = a_x;
        out->y_center = a_y;
        out->x_below = b_x;
        out->y_below = b_y;
        out->x_above = c_x;
        out->y_above = c_y;
    }
}
