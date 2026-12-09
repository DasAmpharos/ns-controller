// Host tests for the Bluetooth controller side (gamepad.c).
#include <stdio.h>
#include <string.h>

#include "gamepad.h"

static int checks, failures;

void procon_log(const char *fmt, ...) {
    (void)fmt;
}

#define EXPECT(cond, ...)                                                                                              \
    do {                                                                                                               \
        checks++;                                                                                                      \
        if (!(cond)) {                                                                                                 \
            failures++;                                                                                                \
            fprintf(stderr, "FAIL %s:%d: ", __FILE__, __LINE__);                                                       \
            fprintf(stderr, __VA_ARGS__);                                                                              \
            fprintf(stderr, "\n");                                                                                     \
        }                                                                                                              \
    } while (0)

static bool same(const procon_input_t *a, const procon_input_t *b) {
    return a->buttons == b->buttons && a->lx == b->lx && a->ly == b->ly && a->rx == b->rx && a->ry == b->ry;
}

static const procon_input_t NEUTRAL = {0, PROCON_STICK_CENTER, PROCON_STICK_CENTER, PROCON_STICK_CENTER,
                                       PROCON_STICK_CENTER};

static void test_cod(void) {
    EXPECT(gamepad_cod_matches(0x002508), "gamepad (what the 8BitDo reports)");
    EXPECT(gamepad_cod_matches(0x002504), "joystick");
    EXPECT(!gamepad_cod_matches(0x002540), "keyboard");
    EXPECT(!gamepad_cod_matches(0x5A020C), "phone");
    EXPECT(!gamepad_cod_matches(0x240404), "headset");
}

// A full report is our own input block, so packing and parsing must round-trip.
static void test_full_report(void) {
    procon_input_t in = {PROCON_BTN_A | PROCON_BTN_HOME | PROCON_BTN_ZL | PROCON_BTN_LEFT, 0x123, 0xFED, 0x000, 0xFFF};
    uint8_t r[64] = {0x30, 0x42};
    procon_pack_input(&in, r + 2);
    procon_input_t out;
    EXPECT(gamepad_parse_report(r, sizeof(r), &out), "0x30 parses");
    EXPECT(same(&in, &out), "round trip: buttons %06x lx %03x ly %03x rx %03x ry %03x", out.buttons, out.lx, out.ly,
           out.rx, out.ry);

    r[0] = 0x21;
    EXPECT(gamepad_parse_report(r, sizeof(r), &out) && same(&in, &out), "0x21 carries input too");

    r[0] = 0x30;
    r[3] |= 0x30;  // SR, SL (right Joy-Con bits) and the charging grip bit are not passed on
    r[4] |= 0x80;
    r[5] |= 0x30;
    EXPECT(gamepad_parse_report(r, sizeof(r), &out) && out.buttons == in.buttons, "unknown bits dropped: %06x",
           out.buttons);

    EXPECT(!gamepad_parse_report(r, 11, &out), "short report");
    r[0] = 0x81;
    EXPECT(!gamepad_parse_report(r, sizeof(r), &out), "not an input report");
}

static void test_simple_report(void) {
    uint8_t r[12] = {0x3F, 0x01 | 0x80, 0x10 | 0x02, 3, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x80, 0x00, 0x80};
    procon_input_t out;
    EXPECT(gamepad_parse_report(r, sizeof(r), &out), "0x3F parses");
    uint32_t want = PROCON_BTN_B | PROCON_BTN_ZR | PROCON_BTN_HOME | PROCON_BTN_PLUS | PROCON_BTN_DOWN |
                    PROCON_BTN_RIGHT;
    EXPECT(out.buttons == want, "buttons %06x want %06x", out.buttons, want);
    EXPECT(out.lx == 0xFFF && out.ly == 0xFFF, "left stick full right and up: %03x %03x", out.lx, out.ly);
    EXPECT(out.rx == 0x800 && out.ry == 0x800, "right stick centred: %03x %03x", out.rx, out.ry);

    r[3] = 8;
    r[6] = 0xFF;
    r[7] = 0xFF;
    EXPECT(gamepad_parse_report(r, sizeof(r), &out) && !(out.buttons & (PROCON_BTN_DOWN | PROCON_BTN_RIGHT)),
           "hat centred");
    EXPECT(out.ly == 0x001, "full down: %03x", out.ly);
}

static void ack_report(uint8_t subcmd, uint8_t r[64]) {
    memset(r, 0, 64);
    r[0] = 0x21;
    procon_pack_input(&NEUTRAL, r + 2);
    r[13] = 0x80;
    r[14] = subcmd;
}

// Hand-packed stick calibration values: (x, y) pairs, each 3 bytes (x low byte, y low nibble << 4 | x high
// nibble, y high byte).
static const uint8_t CAL_ABOVE[3] = {0xA4, 0x36, 0x5B};  // (0x6A4, 0x5B3)
static const uint8_t CAL_CENTER[3] = {0xF0, 0xC7, 0x80};  // (0x7F0, 0x80C)
static const uint8_t CAL_BELOW[3] = {0xD2, 0x15, 0x61};  // (0x5D2, 0x611)

static void pack_cal(bool left, uint8_t out[9]) {
    const uint8_t *order[3] = {CAL_ABOVE, CAL_CENTER, CAL_BELOW};  // left: above, centre, below
    if (!left) {
        order[0] = CAL_CENTER;  // right: centre, below, above
        order[1] = CAL_BELOW;
        order[2] = CAL_ABOVE;
    }
    for (int i = 0; i < 3; i++) {
        memcpy(out + 3 * i, order[i], 3);
    }
}

static bool cal_is_expected(const gamepad_stick_cal_t *c) {
    return c->x_center == 0x7F0 && c->y_center == 0x80C && c->x_above == 0x6A4 && c->y_above == 0x5B3 &&
           c->x_below == 0x5D2 && c->y_below == 0x611;
}

static void test_stick_cal(void) {
    uint8_t left[9], right[9];
    pack_cal(true, left);
    pack_cal(false, right);
    gamepad_stick_cal_t l, r;
    gamepad_parse_stick_cal(left, true, &l);
    gamepad_parse_stick_cal(right, false, &r);
    EXPECT(cal_is_expected(&l), "left: above, centre, below");
    EXPECT(cal_is_expected(&r), "right: centre, below, above decodes to the same values");
}

// A 0x21 reply to an SPI read (subcommand 0x10): address, length, then the bytes.
static void spi_reply(uint8_t lo, uint8_t hi, uint8_t len, const uint8_t *data, uint8_t r[64]) {
    ack_report(0x10, r);
    r[15] = lo;
    r[16] = hi;
    r[19] = len;
    memcpy(r + 20, data, len);
}

static void test_setup(void) {
    gamepad_t pad;
    uint8_t out[GAMEPAD_OUT_MAX], r[64];
    uint8_t simple[12] = {0x3F, 0, 0, 8, 0, 0x80, 0, 0x80, 0, 0x80, 0, 0x80};
    uint64_t t = 1000000;

    gamepad_connected(&pad, t);
    EXPECT(gamepad_poll(&pad, t, out) == 0, "waits for the controller's first report");
    gamepad_on_report(&pad, simple, sizeof(simple), t + 20000);
    size_t n = gamepad_poll(&pad, t + 20000, out);
    EXPECT(n == 11 && out[0] == 0 && out[9] == 0x03 && out[10] == 0x30, "first: report mode 0x30 (n=%zu)", n);
    EXPECT(out[1] == 0x00 && out[2] == 0x01 && out[3] == 0x40, "neutral rumble");
    EXPECT(gamepad_poll(&pad, t + 70000, out) == 0, "waits for the ACK");

    ack_report(0x30, r);  // an ACK for the wrong subcommand doesn't advance
    EXPECT(gamepad_on_report(&pad, r, sizeof(r), t + 80000) == GAMEPAD_EV_NONE, "wrong ACK: no event");
    n = gamepad_poll(&pad, t + 130000, out);
    EXPECT(n == 11 && out[0] == 1 && out[9] == 0x03, "retry with the next counter");

    ack_report(0x03, r);
    EXPECT(gamepad_on_report(&pad, r, sizeof(r), t + 140000) == GAMEPAD_EV_SETUP_ACK, "report mode ACK");
    n = gamepad_poll(&pad, t + 140000, out);
    EXPECT(n == 11 && out[0] == 2 && out[9] == 0x30 && out[10] == 0x01, "then player lights");

    ack_report(0x30, r);
    gamepad_on_report(&pad, r, sizeof(r), t + 150000);
    n = gamepad_poll(&pad, t + 150000, out);
    EXPECT(n == 10 && out[9] == 0x02, "then device info, no arguments (n=%zu)", n);

    ack_report(0x02, r);
    r[15] = 4;
    r[16] = 0x33;
    r[17] = 3;
    EXPECT(gamepad_on_report(&pad, r, sizeof(r), t + 160000) == GAMEPAD_EV_DEVICE_INFO, "device info event");
    EXPECT(pad.fw_major == 4 && pad.fw_minor == 0x33 && pad.type == 3, "device info read");

    n = gamepad_poll(&pad, t + 160000, out);
    EXPECT(n == 15 && out[9] == 0x10 && out[10] == 0x3D && out[11] == 0x60 && out[14] == 18,
           "then SPI read 0x603D, 18 bytes (n=%zu)", n);

    uint8_t block[22] = {0};
    spi_reply(0x10, 0x80, 22, block, r);  // a late reply for the other address doesn't count
    EXPECT(gamepad_on_report(&pad, r, sizeof(r), t + 170000) == GAMEPAD_EV_NONE, "reply for another address");

    pack_cal(true, block);
    pack_cal(false, block + 9);
    spi_reply(0x3D, 0x60, 18, block, r);
    EXPECT(gamepad_on_report(&pad, r, sizeof(r), t + 180000) == GAMEPAD_EV_FACTORY_CAL, "factory calibration event");
    EXPECT(cal_is_expected(&pad.cal[0]) && cal_is_expected(&pad.cal[1]), "factory calibration read");

    n = gamepad_poll(&pad, t + 180000, out);
    EXPECT(n == 15 && out[9] == 0x10 && out[10] == 0x10 && out[11] == 0x80 && out[14] == 22,
           "then SPI read 0x8010, 22 bytes");

    memset(block, 0xFF, sizeof(block));  // left: no user calibration
    block[11] = 0xB2;  // right: magic, then a calibration with a different centre
    block[12] = 0xA1;
    pack_cal(false, block + 13);
    block[13] = 0x00;
    block[14] = (uint8_t)((block[14] & 0xF0) | 0x08);  // right centre x = 0x800
    spi_reply(0x10, 0x80, 22, block, r);
    EXPECT(gamepad_on_report(&pad, r, sizeof(r), t + 190000) == GAMEPAD_EV_USER_CAL, "user calibration event");
    EXPECT(pad.user_cal == 2, "right stick only (user_cal=%u)", pad.user_cal);
    EXPECT(cal_is_expected(&pad.cal[0]), "left keeps the factory calibration");
    EXPECT(pad.cal[1].x_center == 0x800 && pad.cal[1].y_center == 0x80C, "right takes the user calibration");

    EXPECT(gamepad_setup_done(&pad), "setup done");
    EXPECT(gamepad_poll(&pad, t + 400000, out) == 0, "nothing more to send");
}

static void test_setup_gives_up(void) {
    gamepad_t pad;
    uint8_t out[GAMEPAD_OUT_MAX];
    uint64_t t = 1000000;

    gamepad_connected(&pad, t);
    EXPECT(gamepad_poll(&pad, t + GAMEPAD_FIRST_REPORT_WAIT_US - 1, out) == 0, "still waiting for a report");
    EXPECT(gamepad_poll(&pad, t + GAMEPAD_FIRST_REPORT_WAIT_US, out) == 11, "silent controller: sent anyway");

    uint64_t t0 = t + GAMEPAD_FIRST_REPORT_WAIT_US;
    int sent = 1;
    for (uint64_t now = t0; now < t0 + 10000000; now += 10000) {
        sent += gamepad_poll(&pad, now, out) ? 1 : 0;
    }
    EXPECT(sent == 14, "report mode is never given up: 5 tries, then once a second (%d)", sent);
    EXPECT(out[9] == 0x03 && !gamepad_setup_done(&pad), "still asking for report mode");
    EXPECT(pad.counter < 16, "counter wraps at 16");

    uint8_t full[64] = {0x30};
    procon_input_t neutral = NEUTRAL;
    procon_pack_input(&neutral, full + 2);
    gamepad_on_report(&pad, full, sizeof(full), t0 + 10000000);
    size_t n = gamepad_poll(&pad, t0 + 10000000, out);
    EXPECT(n == 11 && out[9] == 0x30, "0x30 reports mean report mode took (ACK lost): on to player lights");

    sent = 1;
    for (uint64_t now = t0 + 10000000; now < t0 + 20000000; now += 10000) {
        sent += gamepad_poll(&pad, now, out) ? 1 : 0;
    }
    EXPECT(sent == 20, "the other steps: 5 tries each, then given up (%d)", sent);
    EXPECT(gamepad_setup_done(&pad), "setup done (given up)");
}

static void test_input_lifecycle(void) {
    gamepad_t pad;
    uint8_t out[GAMEPAD_OUT_MAX], r[64] = {0x30};
    uint64_t t = 5000000;
    gamepad_connected(&pad, t);
    procon_input_t a = {PROCON_BTN_A, 0x800, 0x800, 0x800, 0x800};
    procon_pack_input(&a, r + 2);
    gamepad_on_report(&pad, r, sizeof(r), t + 10000);
    procon_input_t got = gamepad_input(&pad);
    EXPECT(same(&got, &a), "A held");
    EXPECT(pad.full_mode, "full mode after a 0x30 report");

    gamepad_poll(&pad, t + 10000 + GAMEPAD_STALE_US - 1, out);
    got = gamepad_input(&pad);
    EXPECT(same(&got, &a), "still held just before the stale timeout");
    gamepad_poll(&pad, t + 10000 + GAMEPAD_STALE_US + 1, out);
    got = gamepad_input(&pad);
    EXPECT(same(&got, &NEUTRAL), "released when reports stop");

    // A report stamped after the poll's now_us (it arrived during the same main loop pass) is fresh, not stale.
    gamepad_on_report(&pad, r, sizeof(r), t + 1000000);
    gamepad_poll(&pad, t + 1000000 - 300, out);
    got = gamepad_input(&pad);
    EXPECT(same(&got, &a), "a report newer than now_us doesn't count as stale");

    gamepad_on_report(&pad, r, sizeof(r), t + 2000000);
    gamepad_disconnected(&pad);
    got = gamepad_input(&pad);
    EXPECT(same(&got, &NEUTRAL), "released on disconnect");
    gamepad_on_report(&pad, r, sizeof(r), t + 2100000);
    got = gamepad_input(&pad);
    EXPECT(same(&got, &NEUTRAL), "reports after a disconnect are ignored");
    EXPECT(gamepad_poll(&pad, t + 2200000, out) == 0, "nothing sent while disconnected");
}

static void test_window(void) {
    gamepad_t pad;
    uint8_t full[64] = {0x30}, simple[12] = {0x3F, 0, 0, 8, 0, 0x80, 0, 0x80, 0, 0x80, 0, 0x80};
    uint64_t t = 1000000;
    gamepad_connected(&pad, t);
    gamepad_window_t w = gamepad_take_window(&pad);
    EXPECT(w.reports == 0 && w.gap_min_us == 0 && w.gap_max_us == 0, "empty window after connecting");

    gamepad_on_report(&pad, full, sizeof(full), t + 50000);  // first report: no gap (time since connect ignored)
    gamepad_on_report(&pad, full, sizeof(full), t + 58000);
    gamepad_on_report(&pad, simple, sizeof(simple), t + 98000);
    gamepad_on_report(&pad, full, 3, t + 99000);  // too short to parse: not counted
    gamepad_on_report(&pad, full, sizeof(full), t + 109000);
    w = gamepad_take_window(&pad);
    EXPECT(w.reports == 4, "4 reports, got %u", (unsigned)w.reports);
    EXPECT(w.simple == 1, "1 simple report, got %u", (unsigned)w.simple);
    EXPECT(w.gap_min_us == 8000, "min gap 8000, got %u", (unsigned)w.gap_min_us);
    EXPECT(w.gap_max_us == 40000, "max gap 40000, got %u", (unsigned)w.gap_max_us);

    gamepad_on_report(&pad, full, sizeof(full), t + 124000);
    w = gamepad_take_window(&pad);
    EXPECT(w.reports == 1 && w.gap_min_us == 15000 && w.gap_max_us == 15000,
           "a new window measures the gap across the boundary");

    gamepad_connected(&pad, t + 200000);
    gamepad_on_report(&pad, full, sizeof(full), t + 900000);
    w = gamepad_take_window(&pad);
    EXPECT(w.reports == 1 && w.gap_max_us == 0, "reconnecting starts over");
}

static void test_merge(void) {
    procon_input_t brain = {PROCON_BTN_A, 0xFFF, 0x800, 0x800, 0x000};
    procon_input_t pad = {PROCON_BTN_B, 0x800 + GAMEPAD_STICK_DEADZONE, 0x800, 0x000, 0x900};
    procon_input_t m = gamepad_merge(&brain, &pad);
    EXPECT(m.buttons == (PROCON_BTN_A | PROCON_BTN_B), "buttons ORed");
    EXPECT(m.lx == 0xFFF && m.ly == 0x800, "pad left stick inside the deadzone: brain's stick");
    EXPECT(m.rx == 0x000 && m.ry == 0x900, "pad right stick deflected: pad's stick (both axes)");

    m = gamepad_merge(&brain, &NEUTRAL);
    EXPECT(same(&m, &brain), "neutral pad changes nothing");

    EXPECT(!gamepad_stick_deflected(0x800 + GAMEPAD_STICK_DEADZONE, 0x800 - GAMEPAD_STICK_DEADZONE),
           "on the deadzone edge: centred");
    EXPECT(gamepad_stick_deflected(0x800, 0x800 - GAMEPAD_STICK_DEADZONE - 1), "past the edge: deflected");
}

int main(void) {
    test_cod();
    test_full_report();
    test_simple_report();
    test_stick_cal();
    test_setup();
    test_setup_gives_up();
    test_input_lifecycle();
    test_window();
    test_merge();
    printf("gamepad: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
