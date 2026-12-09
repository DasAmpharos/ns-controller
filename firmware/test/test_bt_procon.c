// Host unit tests for bt_procon.c (talking to a real Pro Controller over Bluetooth) and bt_shared.h (the seqlock).
// Vectors are written by hand from the documented layouts, not recorded from another implementation.
#include <stdio.h>
#include <string.h>

#include "bt_procon.h"
#include "bt_shared.h"

static int failures;
static int checks;

void procon_log(const char *fmt, ...) {  // procon.c is linked for procon_pack_input
    (void)fmt;
}

static void expect(int cond, const char *what) {
    checks++;
    if (!cond) {
        failures++;
        fprintf(stderr, "FAIL %s\n", what);
    }
}

static void test_build_subcmd(void) {
    uint8_t out[16];
    size_t n = bt_procon_build_subcmd(0x03, 0x30, (const uint8_t[]){0x01}, 1, out);
    const uint8_t want[] = {0x03, 0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40, 0x30, 0x01};
    expect(n == sizeof(want) && memcmp(out, want, sizeof(want)) == 0, "subcommand 0x30 0x01: counter, rumble, id, arg");

    n = bt_procon_build_subcmd(0x0f, 0x02, NULL, 0, out);
    expect(n == 10 && out[0] == 0x0f && out[9] == 0x02, "subcommand without args is 10 bytes");

    n = bt_procon_build_subcmd(0x1f, 0x02, NULL, 0, out);
    expect(out[0] == 0x0f, "counter keeps only its low nibble");
    n = bt_procon_build_subcmd(0x10, 0x02, NULL, 0, out);
    expect(out[0] == 0x00, "counter wraps 0x0f -> 0x00");

    uint8_t big[64], args[BT_PROCON_SUBCMD_MAX_ARGS + 1] = {0};
    expect(bt_procon_build_subcmd(0, 0x10, args, BT_PROCON_SUBCMD_MAX_ARGS, big) == 10 + BT_PROCON_SUBCMD_MAX_ARGS,
           "largest argument list fits");
    expect(bt_procon_build_subcmd(0, 0x10, args, BT_PROCON_SUBCMD_MAX_ARGS + 1, big) == 0, "oversized args refused");

    // SPI read request: address 0x603D little endian, length 18.
    n = bt_procon_build_subcmd(1, 0x10, (const uint8_t[]){0x3d, 0x60, 0x00, 0x00, 18}, 5, out);
    expect(n == 15 && out[9] == 0x10 && out[10] == 0x3d && out[11] == 0x60 && out[14] == 18, "spi read request");
}

// A 0x30 report with the given button bytes and 6 stick bytes.
static void make_report(uint8_t id, const uint8_t btn[3], const uint8_t sticks[6], uint8_t out[13]) {
    memset(out, 0, 13);
    out[0] = id;
    out[1] = 0x55;  // timer
    out[2] = 0x91;  // battery 9 (full + charging), connection info 1
    memcpy(out + 3, btn, 3);
    memcpy(out + 6, sticks, 6);
}

static void test_buttons(void) {
    // {byte in report (3..5), bit mask, our constant}, per the documented Pro Controller layout.
    static const struct {
        int byte;
        uint8_t mask;
        uint32_t btn;
        const char *name;
    } map[] = {
        {3, 0x01, PROCON_BTN_Y, "Y"},          {3, 0x02, PROCON_BTN_X, "X"},
        {3, 0x04, PROCON_BTN_B, "B"},          {3, 0x08, PROCON_BTN_A, "A"},
        {3, 0x40, PROCON_BTN_R, "R"},          {3, 0x80, PROCON_BTN_ZR, "ZR"},
        {4, 0x01, PROCON_BTN_MINUS, "MINUS"},  {4, 0x02, PROCON_BTN_PLUS, "PLUS"},
        {4, 0x04, PROCON_BTN_RSTICK, "RSTICK"}, {4, 0x08, PROCON_BTN_LSTICK, "LSTICK"},
        {4, 0x10, PROCON_BTN_HOME, "HOME"},    {4, 0x20, PROCON_BTN_CAPTURE, "CAPTURE"},
        {5, 0x01, PROCON_BTN_DOWN, "DOWN"},    {5, 0x02, PROCON_BTN_UP, "UP"},
        {5, 0x04, PROCON_BTN_RIGHT, "RIGHT"},  {5, 0x08, PROCON_BTN_LEFT, "LEFT"},
        {5, 0x40, PROCON_BTN_L, "L"},          {5, 0x80, PROCON_BTN_ZL, "ZL"},
    };
    const uint8_t center[6] = {0x00, 0x08, 0x80, 0x00, 0x08, 0x80};
    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        uint8_t btn[3] = {0, 0, 0};
        btn[map[i].byte - 3] = map[i].mask;
        uint8_t r[13];
        make_report(0x30, btn, center, r);
        procon_input_t in;
        uint8_t bat = 0xff;
        char what[64];
        snprintf(what, sizeof(what), "button %s maps to PROCON_BTN_%s", map[i].name, map[i].name);
        expect(bt_procon_parse_input(r, sizeof(r), &in, &bat) && in.buttons == map[i].btn, what);
        expect(bat == 9, "battery nibble");
    }
    uint8_t all[3] = {0xff, 0xff, 0xff}, r[13];
    make_report(0x30, all, center, r);
    procon_input_t in;
    expect(bt_procon_parse_input(r, sizeof(r), &in, NULL) && in.buttons == 0xffffff, "all button bits, NULL battery ok");
}

static void test_sticks(void) {
    const uint8_t nobtn[3] = {0, 0, 0};
    uint8_t r[13];
    procon_input_t in;

    // lx=0x000 ly=0x800 rx=0xFFF ry=0x800
    make_report(0x30, nobtn, (const uint8_t[]){0x00, 0x00, 0x80, 0xff, 0x0f, 0x80}, r);
    expect(bt_procon_parse_input(r, sizeof(r), &in, NULL), "parse sticks");
    expect(in.lx == 0x000 && in.ly == 0x800 && in.rx == 0xfff && in.ry == 0x800, "stick extremes and centre");

    // lx=0xFFF ly=0xABC rx=0x123 ry=0x456: both nibble paths.
    make_report(0x30, nobtn, (const uint8_t[]){0xff, 0xcf, 0xab, 0x23, 0x61, 0x45}, r);
    expect(bt_procon_parse_input(r, sizeof(r), &in, NULL), "parse mixed sticks");
    expect(in.lx == 0xfff && in.ly == 0xabc && in.rx == 0x123 && in.ry == 0x456, "stick mixed nibbles");

    // Round trip against the USB side's packer: whatever we emit over USB must decode back.
    for (uint16_t v = 0; v < 0x1000; v += 0x111) {
        procon_input_t src = {0x00a5c3, v, (uint16_t)(0xfff - v), (uint16_t)(v ^ 0x555), (uint16_t)(v ^ 0xaaa)}, dst;
        uint8_t block[11], rep[13] = {0x30, 0};
        procon_pack_input(&src, block);
        memcpy(rep + 2, block, 11);
        expect(bt_procon_parse_input(rep, sizeof(rep), &dst, NULL) && memcmp(&src, &dst, sizeof(src)) == 0,
               "procon_pack_input round trip");
    }
}

static void test_parse_rejects(void) {
    const uint8_t nobtn[3] = {0, 0, 0}, center[6] = {0, 8, 0x80, 0, 8, 0x80};
    uint8_t r[13];
    procon_input_t in = {0};
    make_report(0x3f, nobtn, center, r);
    expect(!bt_procon_parse_input(r, sizeof(r), &in, NULL), "0x3f (simple HID) report rejected");
    make_report(0x81, nobtn, center, r);
    expect(!bt_procon_parse_input(r, sizeof(r), &in, NULL), "0x81 report rejected");
    make_report(0x30, nobtn, center, r);
    expect(!bt_procon_parse_input(r, 11, &in, NULL), "short report rejected");
    expect(bt_procon_parse_input(r, 12, &in, NULL), "12 bytes is enough");
    expect(!bt_procon_parse_input(r, 0, &in, NULL), "empty report rejected");
    expect(!bt_procon_parse_input(r, 1, &in, NULL), "1-byte report rejected");
}

static void test_hidp_header(void) {
    const uint8_t btn[3] = {0x08, 0, 0}, center[6] = {0, 8, 0x80, 0, 8, 0x80};
    uint8_t r[13], with[14];
    make_report(0x30, btn, center, r);
    with[0] = 0xa1;
    memcpy(with + 1, r, sizeof(r));
    procon_input_t a, b;
    expect(bt_procon_parse_input(r, sizeof(r), &a, NULL) && bt_procon_parse_input(with, sizeof(with), &b, NULL) &&
               memcmp(&a, &b, sizeof(a)) == 0 && a.buttons == PROCON_BTN_A,
           "leading 0xA1 is stripped");
    expect(!bt_procon_parse_input(with, 12, &a, NULL), "0xA1 + 11 bytes is short");
}

static void test_subcmd_reply(void) {
    uint8_t r[64] = {0};
    r[0] = 0x21;
    r[13] = 0x90;  // ACK with data
    r[14] = 0x10;  // SPI read
    r[15] = 0x3d;
    r[16] = 0x60;
    uint8_t id = 0, ack = 0;
    const uint8_t *data = NULL;
    size_t len = 0;
    expect(bt_procon_subcmd_reply(r, sizeof(r), &id, &ack, &data, &len), "0x21 reply parsed");
    expect(id == 0x10 && ack == 0x90 && data == r + 15 && len == sizeof(r) - 15, "reply id, ack, data span");
    expect(data[0] == 0x3d && data[1] == 0x60, "reply data");

    uint8_t with[65];
    with[0] = 0xa1;
    memcpy(with + 1, r, sizeof(r));
    expect(bt_procon_subcmd_reply(with, sizeof(with), &id, NULL, &data, &len) && id == 0x10 && data == with + 16 &&
               len == sizeof(r) - 15,
           "reply with 0xA1 header, NULL ack");

    r[0] = 0x30;
    expect(!bt_procon_subcmd_reply(r, sizeof(r), &id, &ack, &data, &len), "0x30 is not a reply");
    r[0] = 0x21;
    expect(!bt_procon_subcmd_reply(r, 14, &id, &ack, &data, &len), "short 0x21 is not a reply");
    expect(bt_procon_subcmd_reply(r, 15, &id, &ack, &data, &len) && len == 0, "reply with no data bytes");
}

static void test_stick_cal(void) {
    // Hand-packed: above (0x6A4, 0x5B3), centre (0x7F0, 0x80C), below (0x5D2, 0x611). Each pair of 12-bit values
    // is x low byte, (y low nibble << 4 | x high nibble), y high byte.
    const uint8_t above[3] = {0xa4, 0x36, 0x5b}, center[3] = {0xf0, 0xc7, 0x80}, below[3] = {0xd2, 0x15, 0x61};
    uint8_t left[9], right[9];
    memcpy(left, above, 3);
    memcpy(left + 3, center, 3);
    memcpy(left + 6, below, 3);
    memcpy(right, center, 3);
    memcpy(right + 3, below, 3);
    memcpy(right + 6, above, 3);

    stick_cal_t l, r;
    bt_procon_parse_stick_cal(left, true, &l);
    bt_procon_parse_stick_cal(right, false, &r);
    expect(l.x_above == 0x6a4 && l.y_above == 0x5b3, "left: max above centre");
    expect(l.x_center == 0x7f0 && l.y_center == 0x80c, "left: centre");
    expect(l.x_below == 0x5d2 && l.y_below == 0x611, "left: min below centre");
    expect(memcmp(&l, &r, sizeof(l)) == 0, "right order (centre, below, above) decodes to the same values");
}

static void test_seqlock(void) {
    bt_state_t shared;
    memset(&shared, 0, sizeof(shared));
    bt_state_t in, out;
    memset(&in, 0, sizeof(in));
    in.input = (procon_input_t){0x123456, 0x001, 0x002, 0x003, 0x004};
    in.phase = BT_PHASE_READY;
    in.battery = 8;
    in.reports = 77;
    in.last_report_ms = 123456;
    bt_state_write(&shared, &in);
    expect((shared.seq & 1) == 0 && shared.seq == 2, "writer leaves seq even, advanced by 2");
    bt_state_read(&shared, &out);
    expect(out.seq == 2 && memcmp(&out.input, &in.input, sizeof(in.input)) == 0 && out.phase == BT_PHASE_READY &&
               out.battery == 8 && out.reports == 77 && out.last_report_ms == 123456,
           "reader sees the written state");
    in.reports = 78;
    bt_state_write(&shared, &in);
    bt_state_read(&shared, &out);
    expect(out.seq == 4 && out.reports == 78, "second write");
}

int main(void) {
    test_build_subcmd();
    test_buttons();
    test_sticks();
    test_parse_rejects();
    test_hidp_header();
    test_subcmd_reply();
    test_stick_cal();
    test_seqlock();
    printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
