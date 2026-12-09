// ns-controller firmware: a wired Nintendo Switch Pro Controller driven by the brain over UART0.
//
// - USB: Pro Controller descriptors + handshake (procon.c), input report every 8 ms or on any state change.
// - UART0 (GP0 TX, GP1 RX, 1 Mbaud): framed protocol (link.c) -- SET_STATE, MACRO_LOAD/RUN/ABORT, STATUS, logs.
// - Keyframe player (player.c) plays brain macros and the built-in BOOTSEL test sequences on the microsecond clock.
// - Safety: if the brain goes quiet for 2 s and nothing is playing, everything is released. Watchdog 1 s.
// - NS_BT_HOST builds only: core 1 runs a Bluetooth HID host (bt_host.c) that pairs with a real controller;
//   core 0 (this file) only reads the state it publishes. NS_BT_PASSTHROUGH additionally forwards it to the Switch.
#include <string.h>

#include "bootsel.h"
#include "hardware/watchdog.h"
#include "link.h"
#include "log.h"
#include "pico/bootrom.h"
#include "pico/stdlib.h"
#include "player.h"
#include "procon.h"
#include "sequences.h"
#include "serial.h"
#include "tusb.h"

#if NS_BT_HOST
#include "bt_host.h"
#include "pico/multicore.h"
#elif defined(CYW43_WL_GPIO_LED_PIN)
#include "pico/cyw43_arch.h"
#endif

#define REPORT_INTERVAL_US 8000  // 0x30 keepalive, same as the Python/Go ports
#define BUTTON_POLL_US 20000  // BOOTSEL poll period (each poll briefly pauses flash access)
#define BUTTON_GAP_US 700000  // presses closer together than this count as one multi-press
#define STATS_INTERVAL_US 60000000
#define WATCHDOG_MS 1000
#define LOG_RESERVE 2048  // TX bytes kept free for protocol replies
#define REBOOT_MAGIC 0x6e734354  // in watchdog scratch[0]: the reboot was asked for
#define BT_PAIR_PRESSES 5  // BOOTSEL presses that start Bluetooth pair mode (NS_BT_HOST builds)
#define BT_LOG_MIN_US 500000  // bt input log: at most this often, and only on change
#define BT_LOG_KEEPALIVE_US 10000000  // ... plus once per this while READY
#define BT_HEARTBEAT_STALL_US 1000000
#define BOOTSEL_LOCKOUT_US 500  // how long core 0 waits for core 1 to park itself before skipping a BOOTSEL poll

static procon_t s_pc;
static player_t s_player;
static link_t s_link;
static bool s_input_dirty;
static uint64_t s_last_report_us;
static int32_t s_brain_macro = -1;  // id of the brain macro playing, -1 for none / a built-in test
static uint64_t s_macro_start_us;
static bool s_safety_active;
static uint64_t s_now_us;
static uint64_t s_loop_max_us;  // longest gap between two main-loop iterations since the last stats line
#if NS_BT_HOST
static bt_state_t s_bt;  // latest state published by core 1, refreshed every loop by bt_poll()
static uint32_t s_bt_rate_hz;
#endif
#if NS_BT_HOST && NS_BT_PASSTHROUGH
static uint64_t s_last_set_state_us;  // when the brain last sent SET_STATE
static bool s_pt_active;  // the Bluetooth controller currently owns the emulated input
#endif

static struct {
    uint32_t rx;
    uint32_t rx_rumble;
    uint32_t tx_replies;
    uint32_t tx_reports;
    uint32_t mounts;
} s_stats;

static inline uint8_t timer_byte(uint64_t now_us) {
    return (uint8_t)(now_us / 5000);  // ticks every 5 ms, like the Python counter thread
}

static bool input_neutral(void) {
    const procon_input_t *in = &s_pc.input;
    return in->buttons == 0 && in->lx == PROCON_STICK_CENTER && in->ly == PROCON_STICK_CENTER &&
           in->rx == PROCON_STICK_CENTER && in->ry == PROCON_STICK_CENTER;
}

static void set_input(const procon_input_t *in) {
    if (memcmp(&s_pc.input, in, sizeof(*in)) != 0) {
        s_pc.input = *in;
        s_input_dirty = true;  // send a report now instead of waiting for the keepalive
    }
}

static void release_all(void) {
    procon_input_t neutral = {0, PROCON_STICK_CENTER, PROCON_STICK_CENTER, PROCON_STICK_CENTER, PROCON_STICK_CENTER};
    set_input(&neutral);
}

// ---- logging over the link -------------------------------------------------------------------------

static void log_sink(const char *line, size_t len) {
    uint8_t wire[LINK_MAX_WIRE];
    uint8_t payload[LINK_MAX_PAYLOAD];
    if (len > sizeof(payload) - 1) {
        len = sizeof(payload) - 1;
    }
    payload[0] = 1;  // info
    memcpy(payload + 1, line, len);
    size_t n = link_encode(MSG_LOG, 0, payload, len + 1, wire);
    serial_write(wire, n, LOG_RESERVE);  // dropped when the link is backed up: logs never block replies
}

// ---- LED -------------------------------------------------------------------------------------------

static bool s_led_ok;
static bool s_led_on;

static void led_init(void) {
#if NS_BT_HOST
    s_led_ok = true;  // core 1 owns the CYW43 (and so the LED); led_set() hands it the wish
#elif defined(CYW43_WL_GPIO_LED_PIN)
    s_led_ok = cyw43_arch_init() == 0;  // Pico W: the LED hangs off the wireless chip
#elif defined(PICO_DEFAULT_LED_PIN)
    gpio_init(PICO_DEFAULT_LED_PIN);
    gpio_set_dir(PICO_DEFAULT_LED_PIN, GPIO_OUT);
    s_led_ok = true;
#endif
}

static void led_set(bool on) {
    if (!s_led_ok || on == s_led_on) {
        return;
    }
    s_led_on = on;
#if NS_BT_HOST
    bt_host_set_led(on);
#elif defined(CYW43_WL_GPIO_LED_PIN)
    cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, on);
#elif defined(PICO_DEFAULT_LED_PIN)
    gpio_put(PICO_DEFAULT_LED_PIN, on);
#endif
}

// Blink codes:
//   fast blink (5 Hz)        not configured by a host
//   slow blink (1 Hz)        configured, waiting for the Switch to start input reports
//   solid, off during press  input reports flowing (blinks off whenever a button is held)
//   short flash every 2 s    USB suspended (console asleep)
static void led_task(uint64_t now_us) {
    uint32_t ms = (uint32_t)(now_us / 1000);
    bool on;
    if (tud_suspended()) {
        on = ms % 2000 < 50;
    } else if (!tud_mounted()) {
        on = (ms / 100) % 2;
    } else if (!s_pc.reports_enabled) {
        on = (ms / 500) % 2;
    } else {
        on = s_pc.input.buttons == 0;
    }
    led_set(on);
}

// ---- USB -------------------------------------------------------------------------------------------

static void usb_tx_task(uint64_t now_us) {
    if (!tud_hid_ready()) {
        return;
    }
    const uint8_t *reply = procon_tx_peek(&s_pc);
    if (reply) {
        if (tud_hid_report(0, reply, PROCON_REPORT_SIZE)) {
            log_hex("tx", reply, PROCON_REPORT_SIZE);
            procon_tx_pop(&s_pc);
            s_stats.tx_replies++;
        }
        return;
    }
    if (s_pc.reports_enabled && (s_input_dirty || now_us - s_last_report_us >= REPORT_INTERVAL_US)) {
        uint8_t report[PROCON_REPORT_SIZE];
        procon_build_input_report(&s_pc, timer_byte(now_us), report);
        if (tud_hid_report(0, report, PROCON_REPORT_SIZE)) {
            s_last_report_us = now_us;
            s_input_dirty = false;
            s_stats.tx_reports++;
        }
    }
}

void tud_mount_cb(void) {
    s_stats.mounts++;
    log_printf("usb: configured by host (mount #%lu)", (unsigned long)s_stats.mounts);
    procon_on_mount(&s_pc);
    s_input_dirty = false;
}

void tud_umount_cb(void) {
    log_printf("usb: unconfigured");
    s_pc.reports_enabled = false;
}

void tud_suspend_cb(bool remote_wakeup_en) {
    log_printf("usb: suspend (remote wakeup %s)", remote_wakeup_en ? "allowed" : "not allowed");
}

void tud_resume_cb(void) {
    log_printf("usb: resume");
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, uint8_t *buffer,
                               uint16_t reqlen) {
    (void)instance;
    (void)buffer;
    (void)reqlen;
    log_printf("usb: GET_REPORT id %02x type %d (unsupported)", report_id, report_type);
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id, hid_report_type_t report_type, const uint8_t *buffer,
                           uint16_t bufsize) {
    (void)instance;
    (void)report_type;
    // Interrupt OUT endpoint: report_id is 0 and buffer[0] is the report ID.
    // Control SET_REPORT: TinyUSB strips the ID into report_id, so put it back.
    uint8_t pkt[PROCON_REPORT_SIZE + 1];
    uint16_t len;
    if (report_id) {
        if (bufsize > PROCON_REPORT_SIZE) {
            bufsize = PROCON_REPORT_SIZE;
        }
        pkt[0] = report_id;
        memcpy(pkt + 1, buffer, bufsize);
        len = (uint16_t)(bufsize + 1);
    } else {
        len = bufsize > sizeof(pkt) ? sizeof(pkt) : bufsize;
        memcpy(pkt, buffer, len);
    }
    if (len == 0) {
        return;
    }
    s_stats.rx++;
    if (pkt[0] == 0x10) {
        s_stats.rx_rumble++;  // rumble-only packets are frequent and uninteresting
    } else {
        log_hex("rx", pkt, len);
    }
    procon_handle_output(&s_pc, pkt, len, timer_byte(time_us_64()));
}

// ---- playing timelines (brain macros and built-in tests) --------------------------------------------

static void play(const sequence_t *seq, int32_t brain_id) {
    s_brain_macro = brain_id;
    s_macro_start_us = time_us_64();
    player_start(&s_player, seq, s_macro_start_us);
}

static void stop_playing(uint8_t result, const char *why) {
    if (!s_player.running) {
        return;
    }
    log_printf("macro: '%s' stopped (%s)", s_player.seq->name, why);
    player_stop(&s_player, &s_pc.input);
    s_input_dirty = true;
    if (s_brain_macro >= 0) {
        link_send_macro_done(&s_link, (uint16_t)s_brain_macro, result, s_macro_start_us,
                             (uint32_t)(time_us_64() - s_macro_start_us));
    }
    s_brain_macro = -1;
}

static void player_task(uint64_t now_us) {
    if (!s_player.running) {
        return;
    }
    if (!(s_pc.reports_enabled && tud_ready())) {
        stop_playing(MACRO_ABORTED, "Switch connection lost");
        return;
    }
    if (player_update(&s_player, now_us, &s_pc.input)) {
        s_input_dirty = true;  // send the new state immediately
    }
    if (!s_player.running) {
        if (s_brain_macro >= 0) {
            link_send_macro_done(&s_link, (uint16_t)s_brain_macro, MACRO_COMPLETED, s_macro_start_us,
                                 (uint32_t)(now_us - s_macro_start_us));
        } else {
            log_printf("test: '%s' done", s_player.seq->name);
        }
        s_brain_macro = -1;
    }
}

// ---- brain link callbacks ----------------------------------------------------------------------------

static void link_write(void *ctx, const uint8_t *data, size_t len) {
    (void)ctx;
    if (!serial_write(data, len, 0)) {
        log_printf("link: TX buffer full, reply dropped");
    }
}

static bool link_set_state(void *ctx, const procon_input_t *state) {
    (void)ctx;
    if (s_player.running) {
        return false;
    }
#if NS_BT_HOST && NS_BT_PASSTHROUGH
    s_last_set_state_us = time_us_64();
#endif
    set_input(state);
    return true;
}

static bool link_run(void *ctx, const sequence_t *seq, uint16_t id) {
    (void)ctx;
    if (s_player.running) {
        return false;
    }
    play(seq, id);
    return true;
}

static void link_abort(void *ctx) {
    (void)ctx;
    stop_playing(MACRO_ABORTED, "ABORT from brain");
    release_all();
}

static uint8_t status_flags(void) {
    uint8_t f = 0;
    f |= tud_mounted() ? STATUS_USB_MOUNTED : 0;
    f |= tud_suspended() ? STATUS_SUSPENDED : 0;
    f |= s_pc.reports_enabled ? STATUS_HANDSHAKE_DONE : 0;
    f |= (s_pc.reports_enabled && tud_ready() && s_now_us - s_last_report_us < 100000) ? STATUS_REPORTS_FLOWING : 0;
    f |= s_player.running ? STATUS_MACRO_RUNNING : 0;
    f |= s_safety_active ? STATUS_SAFETY_RELEASE : 0;
#if NS_BT_HOST
    f |= s_bt.phase == BT_PHASE_READY ? STATUS_BT_CONTROLLER : 0;
#endif
    return f;
}

static void link_status(void *ctx, link_status_t *out) {
    (void)ctx;
    out->flags = status_flags();
    out->uptime_ms = (uint32_t)(time_us_64() / 1000);
    out->macro_id = s_brain_macro >= 0 ? (uint16_t)s_brain_macro : 0;
    out->macro_index = s_player.running ? s_player.next : 0;
}

static void link_reboot(void *ctx, bool bootsel) {
    (void)ctx;
    log_printf("reboot%s requested", bootsel ? " to USB bootloader" : "");
    serial_flush(20000);  // the ACK must leave before we go
    if (bootsel) {
        reset_usb_boot(0, 0);
    }
    watchdog_hw->scratch[0] = REBOOT_MAGIC;
    watchdog_reboot(0, 0, 0);
    while (true) {
        tight_loop_contents();
    }
}

static const link_ops_t LINK_OPS = {link_write, link_set_state, link_run, link_abort, link_status, link_reboot};

static void link_task(uint64_t now_us) {
    uint8_t buf[256];
    size_t n;
    while ((n = serial_read(buf, sizeof(buf))) > 0) {
        link_rx(&s_link, buf, n, now_us);
    }
    // Safety release: the brain went quiet. A playing macro is allowed to finish (it ends neutral).
    bool silent = link_silent(&s_link, now_us);
#if NS_BT_HOST && NS_BT_PASSTHROUGH
    if (s_pt_active) {
        silent = false;  // a person holding the Bluetooth controller is not a stuck button
    }
#endif
    if (silent && !s_player.running && !input_neutral()) {
        log_printf("safety: no word from the brain for %d ms; releasing everything", LINK_SAFETY_TIMEOUT_US / 1000);
        release_all();
        s_safety_active = true;
    } else if (!silent) {
        s_safety_active = false;
    }
}

static void status_task(void) {
    static uint8_t last = 0xFF;
    uint8_t flags = status_flags();
    if (flags != last) {
        last = flags;
        link_send_status_changed(&s_link);
    }
}

// ---- BOOTSEL test sequences ---------------------------------------------------------------------------

static void on_presses(int count) {
#if NS_BT_HOST
    if (count == BT_PAIR_PRESSES) {
        log_printf("bt: %d BOOTSEL presses: asking for pair mode", count);
        bt_request_pair();
        return;
    }
#endif
    if (count < 1 || count > SEQUENCE_COUNT) {
        log_printf("test: %d presses; use 1-%d", count, SEQUENCE_COUNT);
        return;
    }
    if (!(s_pc.reports_enabled && tud_ready())) {
        log_printf("test: not connected to a Switch yet (LED should be solid first)");
        return;
    }
    const sequence_t *seq = &SEQUENCES[count - 1];
    log_printf("test: playing '%s' (%u keyframes)", seq->name, seq->count);
    play(seq, -1);
}

// BOOTSEL shares the flash chip-select line, so bootsel_pressed() stops all flash access. Core 1 executes from
// flash too, so in Bluetooth builds it is parked for the duration. If that fails (core 1 not up yet, or busy in
// a flash write), the poll is skipped and the previous reading stands, so no phantom release/press edge appears.
static bool bootsel_read(bool previous) {
#if NS_BT_HOST
    if (!bt_core1_lockout_ready() || !multicore_lockout_start_timeout_us(BOOTSEL_LOCKOUT_US)) {
        return previous;
    }
    bool pressed = bootsel_pressed();
    multicore_lockout_end_timeout_us(BOOTSEL_LOCKOUT_US);
    return pressed;
#else
    (void)previous;
    return bootsel_pressed();
#endif
}

static void button_task(uint64_t now_us) {
    static uint64_t next_poll_us, last_edge_us;
    static bool was_pressed;
    static int presses;

    if (now_us < next_poll_us) {
        return;
    }
    next_poll_us = now_us + BUTTON_POLL_US;
    bool pressed = bootsel_read(was_pressed);
    if (pressed != was_pressed) {
        was_pressed = pressed;
        last_edge_us = now_us;
        if (pressed) {
            if (s_player.running) {
                stop_playing(MACRO_ABORTED, "BOOTSEL pressed");
                presses = -1;  // swallow this press
            } else if (presses >= 0) {
                presses++;
            }
        } else if (presses < 0) {
            presses = 0;
        }
    }
    if (!pressed && presses > 0 && now_us - last_edge_us > BUTTON_GAP_US) {
        on_presses(presses);
        presses = 0;
    }
}

// ---- Bluetooth controller (core 1 does the work; this side only reads and logs) -----------------------------

#if NS_BT_HOST
static void bt_poll(uint64_t now_us) {
    static uint32_t last_hb;
    static uint64_t hb_change_us;
    static bool hb_started, hb_stalled;
    static procon_input_t logged_input;
    static uint64_t last_log_us, rate_us;
    static uint32_t rate_reports;

    log_poll();

    bt_state_t st;
    bt_state_snapshot(&st);
    if (st.phase != s_bt.phase) {
        log_printf("bt: phase %s -> %s", bt_phase_name(s_bt.phase), bt_phase_name(st.phase));
    }
    s_bt = st;

    // Core 1 heartbeat: core 0 never waits for it, but a stopped core 1 is worth one log line.
    uint32_t hb = bt_core1_heartbeat();
    if (hb != last_hb) {
        last_hb = hb;
        hb_change_us = now_us;
        hb_started = true;
        if (hb_stalled) {
            hb_stalled = false;
            log_printf("bt: core 1 heartbeat resumed");
        }
    } else if (hb_started && !hb_stalled && now_us - hb_change_us > BT_HEARTBEAT_STALL_US) {
        hb_stalled = true;
        log_printf("bt: core 1 heartbeat stopped for >%d ms (USB side keeps running)", BT_HEARTBEAT_STALL_US / 1000);
    }

    // Report rate over 1 s windows
    if (now_us - rate_us >= 1000000) {
        s_bt_rate_hz = (uint32_t)((st.reports - rate_reports) * 1000000ull / (now_us - rate_us));
        rate_reports = st.reports;
        rate_us = now_us;
    }

    if (st.phase == BT_PHASE_READY) {
        bool changed = memcmp(&st.input, &logged_input, sizeof(st.input)) != 0;
        if ((changed && now_us - last_log_us >= BT_LOG_MIN_US) || now_us - last_log_us >= BT_LOG_KEEPALIVE_US) {
            logged_input = st.input;
            last_log_us = now_us;
            log_printf("bt: buttons=0x%06lx L=(%03x,%03x) R=(%03x,%03x) bat=%x rate=%luHz", (unsigned long)st.input.buttons,
                       st.input.lx, st.input.ly, st.input.rx, st.input.ry, st.battery, (unsigned long)s_bt_rate_hz);
        }
    }
}
#endif

#if NS_BT_HOST && NS_BT_PASSTHROUGH
// Experiment hook, not the final design: while a Bluetooth controller is READY and neither a macro nor the brain
// (SET_STATE in the last 2 s) holds the input, the Switch sees the Bluetooth controller.
static void passthrough_task(uint64_t now_us) {
    bool brain_recent = s_last_set_state_us && now_us - s_last_set_state_us < LINK_SAFETY_TIMEOUT_US;
    if (s_bt.phase == BT_PHASE_READY && !s_player.running && !brain_recent) {
        set_input(&s_bt.input);
        s_pt_active = true;
    } else if (s_pt_active) {
        s_pt_active = false;
        if (!s_player.running && !brain_recent) {
            release_all();  // controller went away mid-press: don't leave the last state held
        }
    }
}
#endif

static void stats_task(uint64_t now_us) {
    static uint64_t next_us = STATS_INTERVAL_US;
    if (now_us < next_us) {
        return;
    }
    next_us += STATS_INTERVAL_US;
    log_printf("stats: flags=0x%02x lights=0x%02x rx=%lu rumble=%lu replies=%lu inputs=%lu link_bad=%lu "
               "rx_overflow=%lu loop_max_us=%lu",
               status_flags(), s_pc.player_lights, (unsigned long)s_stats.rx, (unsigned long)s_stats.rx_rumble,
               (unsigned long)s_stats.tx_replies, (unsigned long)s_stats.tx_reports, (unsigned long)s_link.bad_frames,
               (unsigned long)serial_rx_overflows(), (unsigned long)s_loop_max_us);
    s_loop_max_us = 0;
#if NS_BT_HOST
    log_printf("stats: bt_phase=%s bt_reports=%lu bt_logdrop=%lu", bt_phase_name(s_bt.phase),
               (unsigned long)s_bt.reports, (unsigned long)log_dropped());
#endif
}

int main(void) {
    uint8_t reset_reason = 0;  // power on
    if (watchdog_caused_reboot()) {
        reset_reason = watchdog_hw->scratch[0] == REBOOT_MAGIC ? 2 : 1;  // asked for / watchdog
    }
    watchdog_hw->scratch[0] = 0;

    serial_init(SERIAL_BAUD);
    link_init(&s_link, &LINK_OPS, NULL, FW_HASH, "ns-controller " FW_VERSION " (" PICO_BOARD ")");
    log_init(log_sink);
    link_send_boot(&s_link, reset_reason);
    log_printf("ns-controller firmware %s (%s)%s", FW_VERSION, PICO_BOARD,
               reset_reason == 1 ? " -- rebooted by WATCHDOG" : "");

    led_init();
#if NS_BT_HOST
    bt_host_start();
#endif
    procon_init(&s_pc);
    tud_init(0);
    watchdog_enable(WATCHDOG_MS, true);

    uint64_t prev_loop_us = 0;
    while (true) {
        uint64_t now_us = time_us_64();
        s_now_us = now_us;
        if (prev_loop_us && now_us - prev_loop_us > s_loop_max_us) {
            s_loop_max_us = now_us - prev_loop_us;
        }
        prev_loop_us = now_us;
        tud_task();
        usb_tx_task(now_us);
        link_task(now_us);
        button_task(now_us);
        player_task(now_us);
#if NS_BT_HOST
        bt_poll(now_us);
#else
        log_poll();
#endif
#if NS_BT_HOST && NS_BT_PASSTHROUGH
        passthrough_task(now_us);
#endif
        usb_tx_task(now_us);  // push a state change immediately rather than next iteration
        status_task();
        led_task(now_us);
        stats_task(now_us);
        serial_drain();
        watchdog_update();
    }
}
