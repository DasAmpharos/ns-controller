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

static void test_setup(void) {
    gamepad_t pad;
    uint8_t out[GAMEPAD_OUT_MAX], r[64];
    uint64_t t = 1000000;

    gamepad_connected(&pad, t);
    size_t n = gamepad_poll(&pad, t, out);
    EXPECT(n == 11 && out[0] == 0 && out[9] == 0x03 && out[10] == 0x30, "first: report mode 0x30 (n=%zu)", n);
    EXPECT(out[1] == 0x00 && out[2] == 0x01 && out[3] == 0x40, "neutral rumble");
    EXPECT(gamepad_poll(&pad, t + 50000, out) == 0, "waits for the ACK");

    ack_report(0x30, r);  // an ACK for the wrong subcommand doesn't advance
    gamepad_on_report(&pad, r, sizeof(r), t + 60000);
    n = gamepad_poll(&pad, t + 110000, out);
    EXPECT(n == 11 && out[0] == 1 && out[9] == 0x03, "retry with the next counter");

    ack_report(0x03, r);
    gamepad_on_report(&pad, r, sizeof(r), t + 120000);
    n = gamepad_poll(&pad, t + 120000, out);
    EXPECT(n == 11 && out[0] == 2 && out[9] == 0x30 && out[10] == 0x01, "then player lights");

    int sent = 1;
    for (uint64_t now = t + 120000; now < t + 2000000; now += 10000) {
        sent += gamepad_poll(&pad, now, out) ? 1 : 0;
    }
    EXPECT(sent == 5, "never acknowledged: 5 tries, then give up (%d)", sent);

    for (int i = 0; i < 20; i++) {
        gamepad_poll(&pad, t + 3000000 + (uint64_t)i * 200000, out);
    }
    EXPECT(pad.counter < 16, "counter wraps at 16");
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
    test_setup();
    test_input_lifecycle();
    test_window();
    test_merge();
    printf("gamepad: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
