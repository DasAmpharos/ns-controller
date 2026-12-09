#include "gamepad.h"

#include <string.h>

#define SETUP_RETRY_US 100000
#define SETUP_TRIES 5
#define SETUP_MODE_RETRY_US 1000000  // report mode after SETUP_TRIES unanswered tries: keep asking this often

// Buttons a controller's full report may set that we pass on (drops SL/SR and the charging-grip bit).
#define KNOWN_BUTTONS                                                                                                  \
    (PROCON_BTN_Y | PROCON_BTN_X | PROCON_BTN_B | PROCON_BTN_A | PROCON_BTN_R | PROCON_BTN_ZR | PROCON_BTN_MINUS |     \
     PROCON_BTN_PLUS | PROCON_BTN_RSTICK | PROCON_BTN_LSTICK | PROCON_BTN_HOME | PROCON_BTN_CAPTURE |                  \
     PROCON_BTN_DOWN | PROCON_BTN_UP | PROCON_BTN_RIGHT | PROCON_BTN_LEFT | PROCON_BTN_L | PROCON_BTN_ZL)

// Sent once per connection, each after the previous one is acknowledged (or retried out). Report mode first, so
// input works as soon as possible, and it is never given up on: without full reports the stale release can't work.
// The rest only feeds the log.
static const struct {
    uint8_t subcmd;
    uint8_t n;
    uint8_t args[5];
    gamepad_event_t event;
} SETUP[] = {
    {0x03, 1, {0x30}, GAMEPAD_EV_SETUP_ACK},  // input report mode: full 0x30 reports, streamed
    {0x30, 1, {0x01}, GAMEPAD_EV_SETUP_ACK},  // player lights: player 1 (the controller stops blinking)
    {0x02, 0, {0}, GAMEPAD_EV_DEVICE_INFO},  // device info: firmware version, type
    {0x10, 5, {0x3D, 0x60, 0x00, 0x00, 18}, GAMEPAD_EV_FACTORY_CAL},  // SPI read 0x603D: factory stick calibration
    {0x10, 5, {0x10, 0x80, 0x00, 0x00, 22}, GAMEPAD_EV_USER_CAL},  // SPI read 0x8010: user stick calibration
};
#define SETUP_COUNT (sizeof(SETUP) / sizeof(SETUP[0]))

static const procon_input_t NEUTRAL = {0, PROCON_STICK_CENTER, PROCON_STICK_CENTER, PROCON_STICK_CENTER,
                                       PROCON_STICK_CENTER};

bool gamepad_cod_matches(uint32_t cod) {
    uint8_t major = (cod >> 8) & 0x1F;
    uint8_t minor = (cod >> 2) & 0x0F;  // peripheral minor class, low bits: 1 joystick, 2 gamepad
    return major == 0x05 && (minor == 0x01 || minor == 0x02);
}

static void unpack_stick(const uint8_t *p, uint16_t *x, uint16_t *y) {
    *x = (uint16_t)(p[0] | (p[1] & 0x0F) << 8);
    *y = (uint16_t)(p[1] >> 4 | p[2] << 4);
}

static uint16_t flip_y(uint16_t v) {
    return v == 0 ? 0xFFF : (uint16_t)(0x1000 - v);  // keeps the centre at 0x800
}

// Simple HID mode (0x3F), what a Pro Controller sends before it is told to switch to full reports.
static void parse_simple(const uint8_t *buf, procon_input_t *out) {
    static const struct {
        uint8_t byte, bit;
        uint32_t button;
    } MAP[] = {
        {1, 0, PROCON_BTN_B},      {1, 1, PROCON_BTN_A},       {1, 2, PROCON_BTN_Y},      {1, 3, PROCON_BTN_X},
        {1, 4, PROCON_BTN_L},      {1, 5, PROCON_BTN_R},       {1, 6, PROCON_BTN_ZL},     {1, 7, PROCON_BTN_ZR},
        {2, 0, PROCON_BTN_MINUS},  {2, 1, PROCON_BTN_PLUS},    {2, 2, PROCON_BTN_LSTICK}, {2, 3, PROCON_BTN_RSTICK},
        {2, 4, PROCON_BTN_HOME},   {2, 5, PROCON_BTN_CAPTURE},
    };
    // Hat: 0 = up, clockwise in eighths, 8 = centred.
    static const uint32_t HAT[8] = {
        PROCON_BTN_UP,
        PROCON_BTN_UP | PROCON_BTN_RIGHT,
        PROCON_BTN_RIGHT,
        PROCON_BTN_DOWN | PROCON_BTN_RIGHT,
        PROCON_BTN_DOWN,
        PROCON_BTN_DOWN | PROCON_BTN_LEFT,
        PROCON_BTN_LEFT,
        PROCON_BTN_UP | PROCON_BTN_LEFT,
    };
    out->buttons = 0;
    for (size_t i = 0; i < sizeof(MAP) / sizeof(MAP[0]); i++) {
        if (buf[MAP[i].byte] & (1u << MAP[i].bit)) {
            out->buttons |= MAP[i].button;
        }
    }
    if (buf[3] < 8) {
        out->buttons |= HAT[buf[3]];
    }
    // 16-bit axes, centre 0x8000, Y growing downwards (HID convention); the Switch wants 12-bit, Y up.
    uint16_t axes[4];
    for (int i = 0; i < 4; i++) {
        axes[i] = (uint16_t)((buf[4 + 2 * i] | buf[5 + 2 * i] << 8) >> 4);
    }
    out->lx = axes[0];
    out->ly = flip_y(axes[1]);
    out->rx = axes[2];
    out->ry = flip_y(axes[3]);
}

bool gamepad_parse_report(const uint8_t *buf, size_t len, procon_input_t *out) {
    if (len >= 12 && (buf[0] == 0x30 || buf[0] == 0x21)) {
        // Same layout we send the Switch: [1] timer, [2] battery, [3..5] buttons, [6..8] left, [9..11] right.
        out->buttons = ((uint32_t)buf[3] | (uint32_t)buf[4] << 8 | (uint32_t)buf[5] << 16) & KNOWN_BUTTONS;
        unpack_stick(buf + 6, &out->lx, &out->ly);
        unpack_stick(buf + 9, &out->rx, &out->ry);
        return true;
    }
    if (len >= 12 && buf[0] == 0x3F) {
        parse_simple(buf, out);
        return true;
    }
    return false;
}

void gamepad_parse_stick_cal(const uint8_t cal[9], bool left, gamepad_stick_cal_t *out) {
    uint16_t ax, ay, bx, by, cx, cy;
    unpack_stick(cal, &ax, &ay);
    unpack_stick(cal + 3, &bx, &by);
    unpack_stick(cal + 6, &cx, &cy);
    if (left) {  // max above, centre, min below
        *out = (gamepad_stick_cal_t){bx, by, ax, ay, cx, cy};
    } else {  // centre, min below, max above
        *out = (gamepad_stick_cal_t){ax, ay, cx, cy, bx, by};
    }
}

void gamepad_connected(gamepad_t *pad, uint64_t now_us) {
    memset(pad, 0, sizeof(*pad));
    pad->connected = true;
    pad->input = NEUTRAL;
    pad->last_report_us = now_us;
    pad->connected_us = now_us;
}

// A 0x21 report that acknowledges the setup subcommand in flight: take what it carries, move to the next step.
static gamepad_event_t on_setup_reply(gamepad_t *pad, const uint8_t *buf, size_t len) {
    if (buf[0] != 0x21 || len < 15 || pad->setup_step >= SETUP_COUNT || pad->setup_tries == 0 ||
        buf[14] != SETUP[pad->setup_step].subcmd || !(buf[13] & 0x80)) {
        return GAMEPAD_EV_NONE;
    }
    const uint8_t *d = buf + 15;  // the reply's data
    size_t n = len - 15;
    gamepad_event_t ev = SETUP[pad->setup_step].event;
    switch (ev) {
    case GAMEPAD_EV_DEVICE_INFO:
        if (n >= 3) {
            pad->fw_major = d[0];
            pad->fw_minor = d[1];
            pad->type = d[2];
        }
        break;
    case GAMEPAD_EV_FACTORY_CAL:
    case GAMEPAD_EV_USER_CAL: {
        // address (4, little-endian), length, data: ignore a late reply to the other read
        const uint8_t *args = SETUP[pad->setup_step].args;
        if (n < 5 || d[0] != args[0] || d[1] != args[1]) {
            return GAMEPAD_EV_NONE;
        }
        if (n < 5u + args[4]) {
            break;  // short: nothing to read, but the step is answered
        }
        const uint8_t *data = d + 5;
        if (ev == GAMEPAD_EV_FACTORY_CAL) {
            gamepad_parse_stick_cal(data, true, &pad->cal[0]);
            gamepad_parse_stick_cal(data + 9, false, &pad->cal[1]);
        } else {
            if (data[0] == 0xB2 && data[1] == 0xA1) {  // magic: a user calibration is stored
                gamepad_parse_stick_cal(data + 2, true, &pad->cal[0]);
                pad->user_cal |= 1;
            }
            if (data[11] == 0xB2 && data[12] == 0xA1) {
                gamepad_parse_stick_cal(data + 13, false, &pad->cal[1]);
                pad->user_cal |= 2;
            }
        }
        break;
    }
    default:
        break;
    }
    pad->setup_step++;
    pad->setup_tries = 0;
    return ev;
}

void gamepad_disconnected(gamepad_t *pad) {
    pad->connected = false;
    pad->full_mode = false;
    pad->input = NEUTRAL;
}

gamepad_event_t gamepad_on_report(gamepad_t *pad, const uint8_t *buf, size_t len, uint64_t now_us) {
    if (!pad->connected || len == 0) {
        return GAMEPAD_EV_NONE;
    }
    gamepad_event_t ev = on_setup_reply(pad, buf, len);
    procon_input_t in;
    if (gamepad_parse_report(buf, len, &in)) {
        gamepad_window_t *w = &pad->window;
        if (pad->have_report) {
            uint64_t gap64 = now_us - pad->last_report_us;
            uint32_t gap = gap64 > UINT32_MAX ? UINT32_MAX : (uint32_t)gap64;
            if (w->gap_max_us == 0 || gap < w->gap_min_us) {
                w->gap_min_us = gap;
            }
            if (gap > w->gap_max_us) {
                w->gap_max_us = gap;
            }
        }
        w->reports++;
        w->simple += buf[0] == 0x3F;
        pad->have_report = true;
        pad->input = in;
        pad->last_report_us = now_us;
        if (buf[0] == 0x30) {
            pad->full_mode = true;
            if (pad->setup_step == 0) {
                pad->setup_step = 1;  // full reports are flowing, so report mode took (its ACK went missing)
                pad->setup_tries = 0;
            }
        }
    }
    return ev;
}

bool gamepad_setup_done(const gamepad_t *pad) {
    return pad->setup_step >= SETUP_COUNT;
}

size_t gamepad_poll(gamepad_t *pad, uint64_t now_us, uint8_t out[GAMEPAD_OUT_MAX]) {
    if (!pad->connected) {
        return 0;
    }
    // now_us may be older than the last report (the caller took it before this pass's reports came in): compare
    // so that can't wrap around to "stale". That bug released every held button whenever a report arrived early
    // in the main loop pass, until the next report, the stutter seen on 2026-12-08.
    if (pad->full_mode && now_us > pad->last_report_us + GAMEPAD_STALE_US) {
        pad->input = NEUTRAL;  // a held button can't stick if the controller drops off without a disconnect
    }
    if (pad->setup_step >= SETUP_COUNT) {
        return 0;
    }
    if (pad->setup_step == 0 && pad->setup_tries == 0 && !pad->have_report &&
        now_us < pad->connected_us + GAMEPAD_FIRST_REPORT_WAIT_US) {
        return 0;  // the controller isn't talking yet
    }
    bool mode_overdue = pad->setup_step == 0 && pad->setup_tries >= SETUP_TRIES;
    if (pad->setup_tries > 0 &&
        now_us - pad->setup_sent_us < (mode_overdue ? SETUP_MODE_RETRY_US : SETUP_RETRY_US)) {
        return 0;
    }
    if (pad->setup_tries >= SETUP_TRIES && !mode_overdue) {
        pad->setup_step++;  // never acknowledged: it only fed the log, carry on
        pad->setup_tries = 0;
        if (pad->setup_step >= SETUP_COUNT) {
            return 0;
        }
    }
    static const uint8_t RUMBLE_NEUTRAL[8] = {0x00, 0x01, 0x40, 0x40, 0x00, 0x01, 0x40, 0x40};
    out[0] = pad->counter;
    pad->counter = (uint8_t)((pad->counter + 1) & 0x0F);
    memcpy(out + 1, RUMBLE_NEUTRAL, sizeof(RUMBLE_NEUTRAL));
    out[9] = SETUP[pad->setup_step].subcmd;
    memcpy(out + 10, SETUP[pad->setup_step].args, SETUP[pad->setup_step].n);
    if (pad->setup_tries < UINT8_MAX) {
        pad->setup_tries++;
    }
    pad->setup_sent_us = now_us;
    return 10u + SETUP[pad->setup_step].n;
}

void gamepad_send_failed(gamepad_t *pad) {
    if (pad->setup_tries > 0) {
        pad->setup_tries--;
    }
}

gamepad_window_t gamepad_take_window(gamepad_t *pad) {
    gamepad_window_t w = pad->window;
    memset(&pad->window, 0, sizeof(pad->window));
    return w;
}

procon_input_t gamepad_input(const gamepad_t *pad) {
    return pad->connected ? pad->input : NEUTRAL;
}

bool gamepad_stick_deflected(uint16_t x, uint16_t y) {
    int dx = (int)x - PROCON_STICK_CENTER, dy = (int)y - PROCON_STICK_CENTER;
    return dx > GAMEPAD_STICK_DEADZONE || dx < -GAMEPAD_STICK_DEADZONE || dy > GAMEPAD_STICK_DEADZONE ||
           dy < -GAMEPAD_STICK_DEADZONE;
}

procon_input_t gamepad_merge(const procon_input_t *brain, const procon_input_t *pad) {
    procon_input_t out = *brain;
    out.buttons |= pad->buttons;
    if (gamepad_stick_deflected(pad->lx, pad->ly)) {
        out.lx = pad->lx;
        out.ly = pad->ly;
    }
    if (gamepad_stick_deflected(pad->rx, pad->ry)) {
        out.rx = pad->rx;
        out.ry = pad->ry;
    }
    return out;
}
