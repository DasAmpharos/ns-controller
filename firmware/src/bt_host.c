// Bluetooth HID host on core 1: finds a Switch Pro Controller (pairing mode) or accepts its reconnects, runs the
// Pro Controller handshake and publishes its input to core 0. Structure follows BTstack's hid_host_demo.c (BSD-like
// BlueKitchen licence, free on RP2xxx); the Pro Controller subcommands follow dekuNukem's reverse-engineering notes.
//
// Threading: bt_host_start / bt_state_snapshot / bt_host_set_led / bt_request_pair / bt_core1_* are called from
// core 0. Everything else runs on core 1 (BTstack callbacks, run-loop timers, cyw43_arch_poll). Logging from core 1
// goes through log.c's queue.
#include "bt_host.h"

#include <string.h>

#include "bt_procon.h"
#include "btstack.h"
#include "hardware/sync.h"
#include "log.h"
#include "pico/cyw43_arch.h"
#include "pico/multicore.h"
#include "pico/stdlib.h"

#define PAIR_WINDOW_MS 60000  // pair mode length: after boot with no bonded controller, or on request
#define INQUIRY_UNITS 10  // x1.28 s per inquiry run; repeated until the pair window ends
#define TICK_MS 10  // handshake / pairing housekeeping period
#define SUBCMD_TIMEOUT_MS 200
#define SUBCMD_TRIES 8
#define FIRST_REPORT_WAIT_MS 1000  // handshake waits for the controller's first input report, at most this long
#define STEP_SEND_GIVE_UP_MS 3000  // BTstack would not accept a send for this long
#define STATS_WINDOW_MS 10000
#define HID_DESCRIPTOR_STORAGE 300
#define CORE1_STACK_BYTES 8192  // BTstack callbacks + vsnprintf for the logs: more than the 4 KB default
#define CLASS_OF_DEVICE 0x2C010C  // computer / laptop, with the usual rendering/capturing service bits

static uint32_t s_core1_stack[CORE1_STACK_BYTES / 4];

// ---- shared with core 0 --------------------------------------------------------------------------------

static bt_state_t s_shared;
static volatile uint32_t s_heartbeat;
static volatile bool s_led_wish;
static volatile bool s_pair_request;

// ---- core 1 state --------------------------------------------------------------------------------------

static bt_state_t s_pub;  // what core 1 last published (seq is ignored on write)
static btstack_packet_callback_registration_t s_hci_cb;
static btstack_timer_source_t s_timer;
static uint8_t s_hid_descriptor[HID_DESCRIPTOR_STORAGE];

static bool s_stack_working;
static uint16_t s_cid;  // hid_cid of the current connection attempt / connection, 0 for none
static bd_addr_t s_peer;
static bool s_have_peer;
static uint32_t s_pair_until_ms;  // 0: not in pair mode
static bool s_inquiring;
static bool s_cand_valid;
static bd_addr_t s_cand;
static uint32_t s_incoming_ms;  // controller paged us: closest thing we have to "controller powered on"
static uint32_t s_open_ms;
static bool s_logged_3f;
static bool s_heard_report;  // an input report arrived on this connection: the controller is listening

// Pro Controller handshake: one subcommand in flight at a time.
typedef struct {
    uint8_t id;
    uint8_t args[5];
    uint8_t n;
} hs_step_t;

static const hs_step_t HS_STEPS[] = {
    {0x02, {0}, 0},  // device info
    {0x10, {0x3d, 0x60, 0x00, 0x00, 18}, 5},  // SPI read 0x603D, 18 bytes: factory stick calibration
    {0x10, {0x10, 0x80, 0x00, 0x00, 22}, 5},  // SPI read 0x8010, 22 bytes: user stick calibration
    {0x03, {0x30}, 1},  // input report mode: full (0x30)
    {0x30, {0x01}, 1},  // player lights: player 1, so the user can see it's connected
};
#define HS_STEP_COUNT ((uint8_t)(sizeof(HS_STEPS) / sizeof(HS_STEPS[0])))

static uint8_t s_hs_step;
static uint8_t s_hs_tries;
static bool s_hs_sent;
static uint32_t s_hs_deadline_ms;
static uint32_t s_hs_step_started_ms;
static uint8_t s_counter;
static uint8_t s_cmd[10 + 5];  // BTstack keeps the pointer until the packet is out, so this must persist
static stick_cal_t s_cal_left, s_cal_right;

// Report statistics (per 10 s window)
static uint32_t s_win_start_ms;
static uint32_t s_win_reports;
static uint32_t s_gap_min_us, s_gap_max_us;
static uint32_t s_last_report_us;
static bool s_have_last_report;

static inline uint32_t now_ms(void) {
    return to_ms_since_boot(get_absolute_time());
}

static const char *const PHASE_NAMES[] = {"OFF", "INIT", "IDLE", "PAIRING", "CONNECTING", "HANDSHAKE", "READY", "FAILED"};

const char *bt_phase_name(uint8_t phase) {
    return phase < sizeof(PHASE_NAMES) / sizeof(PHASE_NAMES[0]) ? PHASE_NAMES[phase] : "?";
}

// ---- publishing ----------------------------------------------------------------------------------------

static void publish(void) {
    bt_state_write(&s_shared, &s_pub);
}

static void publish_neutral(void) {
    s_pub.input = (procon_input_t){0, PROCON_STICK_CENTER, PROCON_STICK_CENTER, PROCON_STICK_CENTER, PROCON_STICK_CENTER};
    publish();
}

static void set_phase(bt_phase_t p) {
    if (s_pub.phase != p) {
        s_pub.phase = (uint8_t)p;
        publish();
    }
}

// ---- core 0 API ----------------------------------------------------------------------------------------

void bt_state_snapshot(bt_state_t *out) {
    bt_state_read(&s_shared, out);
}

uint32_t bt_core1_heartbeat(void) {
    return s_heartbeat;
}

void bt_host_set_led(bool on) {
    s_led_wish = on;
}

void bt_request_pair(void) {
    s_pair_request = true;
}

bool bt_core1_lockout_ready(void) {
    return multicore_lockout_victim_is_initialized(1);
}

// ---- pairing / connecting ----------------------------------------------------------------------------------

static void start_pair_mode(const char *why) {
    s_pair_until_ms = now_ms() + PAIR_WINDOW_MS;
    if (!s_pair_until_ms) {
        s_pair_until_ms = 1;
    }
    log_printf("bt: pair mode for %d s (%s)", PAIR_WINDOW_MS / 1000, why);
}

static void end_pair_mode(const char *why) {
    if (!s_pair_until_ms) {
        return;
    }
    s_pair_until_ms = 0;
    log_printf("bt: pair mode over (%s)", why);
    if (s_inquiring) {
        gap_inquiry_stop();
    }
    if (s_pub.phase == BT_PHASE_PAIRING) {
        set_phase(BT_PHASE_IDLE);
    }
}

static void connect_to(const bd_addr_t addr, const char *why) {
    uint8_t status = hid_host_connect((uint8_t *)addr, HID_PROTOCOL_MODE_REPORT, &s_cid);
    log_printf("bt: connecting to %s (%s): status 0x%02x", bd_addr_to_str(addr), why, status);
    if (status == ERROR_CODE_SUCCESS) {
        set_phase(BT_PHASE_CONNECTING);
    } else {
        s_cid = 0;
        set_phase(BT_PHASE_IDLE);
    }
}

static void on_stack_working(void) {
    s_stack_working = true;
    set_phase(BT_PHASE_IDLE);

    bd_addr_t local;
    gap_local_bd_addr(local);
    log_printf("bt: stack up, local address %s", bd_addr_to_str(local));

    // The Pico port's btstack_cyw43_init installs the TLV link-key DB for Classic; confirm it by counting keys.
    int keys = 0;
    btstack_link_key_iterator_t it;
    if (gap_link_key_iterator_init(&it)) {
        bd_addr_t addr;
        link_key_t key;
        link_key_type_t type;
        while (gap_link_key_iterator_get_next(&it, addr, key, &type)) {
            log_printf("bt: bonded %s (link key type %d)", bd_addr_to_str(addr), (int)type);
            if (keys == 0) {
                bd_addr_copy(s_peer, addr);
                s_have_peer = true;
            }
            keys++;
        }
        gap_link_key_iterator_done(&it);
    } else {
        log_printf("bt: link key DB unavailable (iterator init failed)");
    }
    log_printf("bt: %d link key(s) stored", keys);

    if (keys == 0) {
        start_pair_mode("no bonded controller");
    } else {
        // No outgoing connect here: on hardware it raced the controller's own reconnect and the handshake then
        // got no replies. The controller pages us when it powers on; we stay connectable.
        log_printf("bt: waiting for %s to reconnect", bd_addr_to_str(s_peer));
    }
}

// ---- Pro Controller handshake --------------------------------------------------------------------------------

static void hs_fail(const char *why) {
    log_printf("bt: handshake failed at step %u (subcommand 0x%02x): %s", s_hs_step,
               s_hs_step < HS_STEP_COUNT ? HS_STEPS[s_hs_step].id : 0, why);
    set_phase(BT_PHASE_FAILED);
    publish_neutral();
    if (s_cid) {
        hid_host_disconnect(s_cid);
    }
}

static void hs_start(void) {
    s_hs_step = 0;
    s_hs_tries = 0;
    s_hs_sent = false;
    s_hs_step_started_ms = now_ms();
    set_phase(BT_PHASE_HANDSHAKE);
}

static void hs_advance(uint32_t now) {
    s_hs_step++;
    s_hs_tries = 0;
    s_hs_sent = false;
    s_hs_step_started_ms = now;
    if (s_hs_step >= HS_STEP_COUNT) {
        log_printf("bt: READY (%lu ms after the connection opened, %lu ms after the controller paged us)",
                   (unsigned long)(now - s_open_ms), (unsigned long)(now - s_incoming_ms));
        s_have_last_report = false;
        s_win_start_ms = now;
        s_win_reports = 0;
        s_gap_min_us = UINT32_MAX;
        s_gap_max_us = 0;
        set_phase(BT_PHASE_READY);
    }
}

static void log_cal(const char *label, const stick_cal_t *c) {
    log_printf("bt: %s cal: centre (%03x,%03x) above (%03x,%03x) below (%03x,%03x)", label, c->x_center, c->y_center,
               c->x_above, c->y_above, c->x_below, c->y_below);
}

static void hs_handle_reply(const uint8_t *d, size_t len) {
    switch (HS_STEPS[s_hs_step].id) {
    case 0x02:  // fw version (2), type, 0x02, MAC (6), 0x01, colour setting
        if (len >= 10) {
            log_printf("bt: device info: fw %u.%02u type %u mac %02x:%02x:%02x:%02x:%02x:%02x", d[0], d[1], d[2], d[4],
                       d[5], d[6], d[7], d[8], d[9]);
        } else {
            log_printf("bt: device info reply too short (%u)", (unsigned)len);
        }
        break;
    case 0x10:  // address (4), length (1), data
        if (len < 5) {
            return;
        }
        if (HS_STEPS[s_hs_step].args[1] == 0x60 && len >= 5 + 18) {
            bt_procon_parse_stick_cal(d + 5, true, &s_cal_left);
            bt_procon_parse_stick_cal(d + 5 + 9, false, &s_cal_right);
            log_cal("factory left", &s_cal_left);
            log_cal("factory right", &s_cal_right);
        } else if (HS_STEPS[s_hs_step].args[1] == 0x80 && len >= 5 + 22) {
            const uint8_t *u = d + 5;
            if (u[0] == 0xb2 && u[1] == 0xa1) {
                bt_procon_parse_stick_cal(u + 2, true, &s_cal_left);
                log_cal("user left", &s_cal_left);
            } else {
                log_printf("bt: no user left-stick calibration (magic %02x %02x)", u[0], u[1]);
            }
            if (u[11] == 0xb2 && u[12] == 0xa1) {
                bt_procon_parse_stick_cal(u + 13, false, &s_cal_right);
                log_cal("user right", &s_cal_right);
            } else {
                log_printf("bt: no user right-stick calibration (magic %02x %02x)", u[11], u[12]);
            }
        }
        break;
    default:
        break;
    }
}

// A 0x21 reply arrived while handshaking: accept it if it answers the step in flight.
static void hs_on_reply(const uint8_t *r, size_t n, uint32_t now) {
    uint8_t id, ack;
    const uint8_t *data;
    size_t len;
    if (s_pub.phase != BT_PHASE_HANDSHAKE || s_hs_step >= HS_STEP_COUNT || !s_hs_sent ||
        !bt_procon_subcmd_reply(r, n, &id, &ack, &data, &len) || id != HS_STEPS[s_hs_step].id) {
        return;
    }
    const hs_step_t *st = &HS_STEPS[s_hs_step];
    if (!(ack & 0x80)) {
        log_printf("bt: subcommand 0x%02x NACK (ack %02x)", id, ack);
        return;  // the timeout resends
    }
    if (id == 0x10 && (len < 2 || data[0] != st->args[0] || data[1] != st->args[1])) {
        return;  // a late reply to the other SPI read
    }
    hs_handle_reply(data, len);
    hs_advance(now);
}

static void hs_task(uint32_t now) {
    if (s_pub.phase != BT_PHASE_HANDSHAKE || s_hs_step >= HS_STEP_COUNT) {
        return;
    }
    const hs_step_t *st = &HS_STEPS[s_hs_step];
    if (s_hs_step == 0 && !s_hs_sent && !s_heard_report && now - s_hs_step_started_ms < FIRST_REPORT_WAIT_MS) {
        return;  // controller not talking yet; subcommands sent now went unanswered on hardware
    }
    if (s_hs_sent) {
        if ((int32_t)(now - s_hs_deadline_ms) < 0) {
            return;
        }
        if (++s_hs_tries >= SUBCMD_TRIES) {
            hs_fail("no reply");
            return;
        }
        log_printf("bt: subcommand 0x%02x: no reply in %d ms, retry %u", st->id, SUBCMD_TIMEOUT_MS, s_hs_tries);
        s_hs_sent = false;
    }
    size_t len = bt_procon_build_subcmd(s_counter++, st->id, st->args, st->n, s_cmd);
    uint8_t status = hid_host_send_report(s_cid, 0x01, s_cmd, (uint16_t)len);
    if (status == ERROR_CODE_SUCCESS) {
        s_hs_sent = true;
        s_hs_deadline_ms = now + SUBCMD_TIMEOUT_MS;
    } else if (now - s_hs_step_started_ms > STEP_SEND_GIVE_UP_MS) {
        hs_fail("BTstack would not send");
    }  // else: the HID connection is not ready for output yet (SDP still running) or the last send is pending
}

// ---- reports ---------------------------------------------------------------------------------------------

static void on_report(const uint8_t *r, size_t n) {
    if (n == 0) {
        return;
    }
    uint32_t now = now_ms();
    uint8_t id = (r[0] == 0xa1 && n > 1) ? r[1] : r[0];  // BTstack leaves the HIDP DATA|INPUT header (0xA1) on
    s_heard_report = true;
    if (id == 0x3f) {
        if (!s_logged_3f) {
            s_logged_3f = true;
            log_printf("bt: simple HID report 0x3f received (full report mode not taken, yet)");
        }
        return;
    }
    if (id == 0x21) {
        hs_on_reply(r, n, now);
    }
    procon_input_t in;
    uint8_t battery;
    if (!bt_procon_parse_input(r, n, &in, &battery)) {
        return;
    }
    if (s_pub.phase != BT_PHASE_HANDSHAKE && s_pub.phase != BT_PHASE_READY) {
        return;
    }
    if (id == 0x30) {
        uint32_t us = time_us_32();
        if (s_have_last_report) {
            uint32_t gap = us - s_last_report_us;
            if (gap < s_gap_min_us) {
                s_gap_min_us = gap;
            }
            if (gap > s_gap_max_us) {
                s_gap_max_us = gap;
            }
        }
        s_last_report_us = us;
        s_have_last_report = true;
        s_pub.reports++;
        s_win_reports++;
        s_pub.last_report_ms = now;
    }
    s_pub.input = in;
    s_pub.battery = battery;
    publish();
}

// ---- BTstack events --------------------------------------------------------------------------------------

static bool is_gamepad(uint32_t cod, const uint8_t *name, uint8_t name_len) {
    if ((cod & 0x1f00) == 0x0500 && (cod & 0x3c) == 0x08) {  // peripheral / gamepad
        return true;
    }
    static const char NAME[] = "Pro Controller";
    return name_len >= sizeof(NAME) - 1 && memcmp(name, NAME, sizeof(NAME) - 1) == 0;
}

static void on_inquiry_result(const uint8_t *packet) {
    bd_addr_t addr;
    gap_event_inquiry_result_get_bd_addr(packet, addr);
    uint32_t cod = gap_event_inquiry_result_get_class_of_device(packet);
    char name[33] = "";
    uint8_t name_len = 0;
    if (gap_event_inquiry_result_get_name_available(packet)) {
        name_len = gap_event_inquiry_result_get_name_len(packet);
        if (name_len > sizeof(name) - 1) {
            name_len = sizeof(name) - 1;
        }
        memcpy(name, gap_event_inquiry_result_get_name(packet), name_len);
        name[name_len] = '\0';
    }
    log_printf("bt: inquiry: %s cod 0x%06lx name '%s'", bd_addr_to_str(addr), (unsigned long)cod, name);
    if (s_cand_valid || s_cid || !is_gamepad(cod, (const uint8_t *)name, name_len)) {
        return;
    }
    log_printf("bt: gamepad found: %s; stopping inquiry", bd_addr_to_str(addr));
    bd_addr_copy(s_cand, addr);
    s_cand_valid = true;
    gap_inquiry_stop();  // connect once GAP_EVENT_INQUIRY_COMPLETE says the radio is free
}

static void on_inquiry_complete(void) {
    s_inquiring = false;
    if (s_cand_valid) {
        s_cand_valid = false;
        connect_to(s_cand, "pair mode");
    }
}

static void on_hid_event(const uint8_t *packet) {
    uint32_t now = now_ms();
    switch (hci_event_hid_meta_get_subevent_code(packet)) {
    case HID_SUBEVENT_INCOMING_CONNECTION:
        if (hid_subevent_incoming_connection_get_status(packet) != ERROR_CODE_SUCCESS) {
            break;
        }
        if (s_cid) {
            log_printf("bt: second incoming connection declined");
            hid_host_decline_connection(hid_subevent_incoming_connection_get_hid_cid(packet));
            break;
        }
        s_incoming_ms = now;
        s_cid = hid_subevent_incoming_connection_get_hid_cid(packet);
        log_printf("bt: incoming connection (t0 for reconnect timing)");
        hid_host_accept_connection(s_cid, HID_PROTOCOL_MODE_REPORT);
        set_phase(BT_PHASE_CONNECTING);
        break;

    case HID_SUBEVENT_CONNECTION_OPENED: {
        uint8_t status = hid_subevent_connection_opened_get_status(packet);
        if (status != ERROR_CODE_SUCCESS) {
            log_printf("bt: connection failed, status 0x%02x", status);
            s_cid = 0;
            set_phase(BT_PHASE_IDLE);
            break;
        }
        s_cid = hid_subevent_connection_opened_get_hid_cid(packet);
        hid_subevent_connection_opened_get_bd_addr(packet, s_peer);
        s_have_peer = true;
        s_open_ms = now;
        if (s_incoming_ms == 0 || s_incoming_ms > now) {
            s_incoming_ms = now;  // we initiated: no earlier reference
        }
        s_logged_3f = false;
        s_heard_report = false;
        end_pair_mode("connected");
        log_printf("bt: connection opened to %s (+%lu ms since the controller paged us)", bd_addr_to_str(s_peer),
                   (unsigned long)(now - s_incoming_ms));
        hs_start();
        break;
    }

    case HID_SUBEVENT_DESCRIPTOR_AVAILABLE:
        log_printf("bt: HID descriptor %s (%u bytes)",
                   hid_subevent_descriptor_available_get_status(packet) == ERROR_CODE_SUCCESS ? "available" : "missing",
                   hid_descriptor_storage_get_descriptor_len(s_cid));
        break;

    case HID_SUBEVENT_REPORT:
        on_report(hid_subevent_report_get_report(packet), hid_subevent_report_get_report_len(packet));
        break;

    case HID_SUBEVENT_SET_PROTOCOL_RESPONSE:
        log_printf("bt: set protocol response: status %u mode %u",
                   hid_subevent_set_protocol_response_get_handshake_status(packet),
                   hid_subevent_set_protocol_response_get_protocol_mode(packet));
        break;

    case HID_SUBEVENT_CONNECTION_CLOSED:
        log_printf("bt: connection closed");
        s_cid = 0;
        s_incoming_ms = 0;
        publish_neutral();
        set_phase(BT_PHASE_IDLE);
        break;

    default:
        break;
    }
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (packet_type != HCI_EVENT_PACKET) {
        return;
    }
    switch (hci_event_packet_get_type(packet)) {
    case BTSTACK_EVENT_STATE:
        if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING && !s_stack_working) {
            on_stack_working();
        }
        break;
    case HCI_EVENT_PIN_CODE_REQUEST: {  // legacy pairing fallback
        bd_addr_t addr;
        hci_event_pin_code_request_get_bd_addr(packet, addr);
        log_printf("bt: PIN code request from %s: answering 0000", bd_addr_to_str(addr));
        gap_pin_code_response(addr, "0000");
        break;
    }
    case HCI_EVENT_USER_CONFIRMATION_REQUEST:  // SSP numeric comparison; BTstack auto-accepts (set in bt_setup)
        log_printf("bt: SSP user confirmation request, value %lu",
                   (unsigned long)hci_event_user_confirmation_request_get_numeric_value(packet));
        break;
    case HCI_EVENT_DISCONNECTION_COMPLETE:
        log_printf("bt: ACL disconnected, reason 0x%02x", hci_event_disconnection_complete_get_reason(packet));
        break;
    case GAP_EVENT_INQUIRY_RESULT:
        on_inquiry_result(packet);
        break;
    case GAP_EVENT_INQUIRY_COMPLETE:
        on_inquiry_complete();
        break;
    case HCI_EVENT_HID_META:
        on_hid_event(packet);
        break;
    default:
        break;
    }
}

// ---- housekeeping timer ------------------------------------------------------------------------------------

static void stats_task(uint32_t now) {
    if (now - s_win_start_ms < STATS_WINDOW_MS) {
        return;
    }
    if (s_pub.phase == BT_PHASE_READY && s_win_reports) {
        log_printf("bt: %lu s window: %lu reports (%lu Hz), gap min %lu max %lu us",
                   (unsigned long)((now - s_win_start_ms) / 1000), (unsigned long)s_win_reports,
                   (unsigned long)(s_win_reports * 1000 / (now - s_win_start_ms)), (unsigned long)s_gap_min_us,
                   (unsigned long)s_gap_max_us);
    }
    s_win_start_ms = now;
    s_win_reports = 0;
    s_gap_min_us = UINT32_MAX;
    s_gap_max_us = 0;
}

static void pair_task(uint32_t now) {
    if (__atomic_exchange_n(&s_pair_request, false, __ATOMIC_SEQ_CST)) {
        start_pair_mode("requested");
    }
    if (!s_pair_until_ms) {
        return;
    }
    if ((int32_t)(now - s_pair_until_ms) >= 0) {
        end_pair_mode("timed out");
        return;
    }
    if (s_stack_working && !s_inquiring && !s_cand_valid && s_cid == 0 &&
        (s_pub.phase == BT_PHASE_IDLE || s_pub.phase == BT_PHASE_PAIRING)) {
        if (gap_inquiry_start(INQUIRY_UNITS) == 0) {
            s_inquiring = true;
            set_phase(BT_PHASE_PAIRING);
        }
    }
}

static void tick(btstack_timer_source_t *ts) {
    uint32_t now = now_ms();
    pair_task(now);
    hs_task(now);
    stats_task(now);
    btstack_run_loop_set_timer(ts, TICK_MS);
    btstack_run_loop_add_timer(ts);
}

// ---- core 1 ------------------------------------------------------------------------------------------------

static void bt_setup(void) {
    gap_set_security_level(LEVEL_2);
    l2cap_init();
    sdp_init();
    hid_host_init(s_hid_descriptor, sizeof(s_hid_descriptor));
    hid_host_register_packet_handler(packet_handler);
    s_hci_cb.callback = &packet_handler;
    hci_add_event_handler(&s_hci_cb);

    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    gap_ssp_set_auto_accept(1);  // BTstack's default is off
    gap_set_bondable_mode(1);
    gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_ROLE_SWITCH);  // no sniff: it would cut the report rate
    hci_set_master_slave_policy(HCI_ROLE_MASTER);  // as hid_host_demo: be master when the controller pages us
    gap_set_class_of_device(CLASS_OF_DEVICE);
    gap_set_local_name("ns-controller");
    gap_connectable_control(1);

    btstack_run_loop_set_timer_handler(&s_timer, tick);
    btstack_run_loop_set_timer(&s_timer, TICK_MS);
    btstack_run_loop_add_timer(&s_timer);

    hci_power_control(HCI_POWER_ON);
}

static void core1_main(void) {
    multicore_lockout_victim_init();  // core 0 may now stop us around bootsel_pressed()
    set_phase(BT_PHASE_INIT);
    bool cyw43_ok = cyw43_arch_init() == 0;
    if (cyw43_ok) {
        bt_setup();
    } else {
        log_printf("bt: cyw43_arch_init failed");
        set_phase(BT_PHASE_FAILED);
    }
    bool led = false;
    while (true) {
        cyw43_arch_poll();
        bool want = s_led_wish;
        if (cyw43_ok && want != led) {
            led = want;
            cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, led);
        }
        s_heartbeat++;
        cyw43_arch_wait_for_work_until(make_timeout_time_ms(1));
    }
}

void bt_host_start(void) {
    s_pub.phase = BT_PHASE_OFF;
    publish_neutral();  // also publishes the OFF phase; core 1 is not running yet
    multicore_lockout_victim_init();  // core 0: flash_safe_execute() from core 1 (link-key writes) locks it out
    multicore_launch_core1_with_stack(core1_main, s_core1_stack, sizeof(s_core1_stack));
}
