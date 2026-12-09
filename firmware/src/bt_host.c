#include "bt_host.h"

#if NSC_BLUETOOTH

#include <string.h>

#include "bt_shared.h"
#include "btstack.h"
#include "gamepad.h"
#include "log.h"
#include "pico/cyw43_arch.h"
#include "pico/multicore.h"
#include "pico/time.h"

#define INQUIRY_UNITS 4  // one inquiry round: 4 x 1.28 s
#define WINDOW_US 10000000  // report timing is logged this often while a controller is connected
#define CORE1_STACK_BYTES 8192  // BTstack callbacks + vsnprintf for the logs: more than the 4 KB default
#define LOCKOUT_US 500  // how long core 0 waits for core 1 to park before giving up
#define PAIR_REQ_SET 0x100u  // s_pair_req: a request is pending (low byte: seconds, 0 = close the window)
#define PASS_MAX_US 10000  // a core 0 loop pass longer than this means core 0 was paused (a flash write)

static const procon_input_t NEUTRAL = {0, PROCON_STICK_CENTER, PROCON_STICK_CENTER, PROCON_STICK_CENTER,
                                       PROCON_STICK_CENTER};

// ---- shared between the cores ----------------------------------------------------------------------------

// Core 1 writes, core 0 reads (seqlock). Neutral until core 1's first publish: zeroed sticks would be full deflection.
static bt_shared_t s_shared = {.input = {0, PROCON_STICK_CENTER, PROCON_STICK_CENTER, PROCON_STICK_CENTER,
                                         PROCON_STICK_CENTER}};
static uint32_t s_pair_req;  // core 0 sets, core 1 takes (atomic exchange)
static bool s_forget_req;  // ditto
static bool s_led_wish;  // core 0 sets, core 1 applies

// ---- core 0 ----------------------------------------------------------------------------------------------

static uint32_t s_core1_stack[CORE1_STACK_BYTES / 4];
static bool s_started;
static bt_shared_t s_snap = {.input = {0, PROCON_STICK_CENTER, PROCON_STICK_CENTER, PROCON_STICK_CENTER,
                                       PROCON_STICK_CENTER}};  // core 1's state as of this loop pass
static uint64_t s_last_task_us;
static uint32_t s_hb_quiet_us;  // core 0 running time since core 1's heartbeat last moved
static bool s_hb_started, s_hb_stalled;

// ---- core 1 ----------------------------------------------------------------------------------------------

typedef enum {
    BT_OFF,  // HCI not up yet
    BT_IDLE,  // connectable; waiting for a paired controller to reconnect
    BT_INQUIRY,  // pairing: searching
    BT_CONNECTING,  // pairing: connecting to what the search found
    BT_CONNECTED,
} bt_state_t;

static bt_state_t s_state;
static uint64_t s_pair_until_us;  // 0: no pairing window
static uint8_t s_pair_request_s;  // asked for before HCI came up
static bool s_inquiry_active;
static bool s_found;
static bd_addr_t s_found_addr;
static bd_addr_t s_addr;  // connected controller
static uint16_t s_cid;
static gamepad_t s_pad;
static bool s_setup_logged;
static uint64_t s_incoming_us;  // the controller paged us: the closest thing to "it was switched on"
static uint64_t s_window_start_us;
static uint32_t s_poll_max_us;  // longest cyw43_arch_poll() (all Bluetooth work) in the current window
static uint8_t s_out[GAMEPAD_OUT_MAX];  // hid_host_send_report() keeps the pointer until the report is sent
static uint32_t s_heartbeat;

static uint8_t s_hid_descriptor[300];
static btstack_packet_callback_registration_t s_hci_reg;

static bool any_link_keys(void) {
    btstack_link_key_iterator_t it;
    bd_addr_t addr;
    link_key_t key;
    link_key_type_t type;
    bool found = false;
    if (gap_link_key_iterator_init(&it)) {
        found = gap_link_key_iterator_get_next(&it, addr, key, &type);
        gap_link_key_iterator_done(&it);
    }
    return found;
}

static bool is_paired(bd_addr_t addr) {
    link_key_t key;
    link_key_type_t type;
    return gap_get_link_key_for_bd_addr(addr, key, &type);
}

static void start_inquiry(void) {
    s_found = false;
    if (gap_inquiry_start(INQUIRY_UNITS) == ERROR_CODE_SUCCESS) {
        s_inquiry_active = true;
        s_state = BT_INQUIRY;
    } else {
        log_printf("bt: inquiry failed to start");
    }
}

static void end_pairing(const char *why) {
    if (s_pair_until_us == 0) {
        return;
    }
    s_pair_until_us = 0;
    if (s_inquiry_active) {
        gap_inquiry_stop();
    }
    if (s_state == BT_INQUIRY) {
        s_state = BT_IDLE;
    }
    log_printf("bt: pairing over (%s)", why);
}

static void open_pairing(uint8_t seconds) {
    if (s_state == BT_CONNECTED || s_state == BT_CONNECTING) {
        log_printf("bt: a controller is already connected; switch it off (or forget it) to pair another");
        return;
    }
    s_pair_until_us = time_us_64() + (uint64_t)seconds * 1000000;
    log_printf("bt: pairing for %u s: put the controller in pairing mode (8BitDo: Switch mode, hold pair 3 s)",
               seconds);
    if (s_state == BT_IDLE) {
        start_inquiry();
    }
}

static void on_connection_opened(const uint8_t *packet) {
    bd_addr_t addr;
    hid_subevent_connection_opened_get_bd_addr(packet, addr);
    uint8_t status = hid_subevent_connection_opened_get_status(packet);
    if (status != ERROR_CODE_SUCCESS) {
        log_printf("bt: connection to %s failed (0x%02x)", bd_addr_to_str(addr), status);
        s_cid = 0;
        s_state = BT_IDLE;
        s_incoming_us = 0;
        if (s_pair_until_us) {
            start_inquiry();  // keep looking while the window is open
        }
        return;
    }
    uint64_t now_us = time_us_64();
    s_cid = hid_subevent_connection_opened_get_hid_cid(packet);
    bd_addr_copy(s_addr, addr);
    s_state = BT_CONNECTED;
    s_window_start_us = now_us;
    s_poll_max_us = 0;
    s_setup_logged = false;
    gamepad_connected(&s_pad, now_us);
    if (s_incoming_us) {
        log_printf("bt: controller %s connected (%lu ms after it paged us)", bd_addr_to_str(addr),
                   (unsigned long)((now_us - s_incoming_us) / 1000));
    } else {
        log_printf("bt: controller %s connected", bd_addr_to_str(addr));
        s_incoming_us = now_us;  // we connected to it: time the setup from here
    }
    end_pairing("connected");
}

// One line per press, release, or stick leaving / returning to centre: with the uptime stamp, a timeline of what
// the controller sent to set against what the player did.
static void log_input_change(const procon_input_t *before) {
    procon_input_t now = gamepad_input(&s_pad);
    if (now.buttons == before->buttons &&
        gamepad_stick_deflected(now.lx, now.ly) == gamepad_stick_deflected(before->lx, before->ly) &&
        gamepad_stick_deflected(now.rx, now.ry) == gamepad_stick_deflected(before->rx, before->ry)) {
        return;
    }
    log_printf("bt: in buttons=0x%06lx L=(%03x,%03x) R=(%03x,%03x)", (unsigned long)now.buttons, now.lx, now.ly,
               now.rx, now.ry);
}

static void log_cal(const char *source, const char *stick, const gamepad_stick_cal_t *c) {
    log_printf("bt: %s %s stick calibration: centre (%03x,%03x) above +(%03x,%03x) below -(%03x,%03x)", source, stick,
               c->x_center, c->y_center, c->x_above, c->y_above, c->x_below, c->y_below);
}

static void log_setup_event(gamepad_event_t ev) {
    switch (ev) {
    case GAMEPAD_EV_DEVICE_INFO:
        log_printf("bt: device info: firmware %u.%02u, type %u%s", s_pad.fw_major, s_pad.fw_minor, s_pad.type,
                   s_pad.type == 3 ? " (Pro Controller)" : "");
        break;
    case GAMEPAD_EV_FACTORY_CAL:
        log_cal("factory", "left", &s_pad.cal[0]);
        log_cal("factory", "right", &s_pad.cal[1]);
        break;
    case GAMEPAD_EV_USER_CAL:
        if (s_pad.user_cal & 1) {
            log_cal("user", "left", &s_pad.cal[0]);
        }
        if (s_pad.user_cal & 2) {
            log_cal("user", "right", &s_pad.cal[1]);
        }
        if (!s_pad.user_cal) {
            log_printf("bt: no user stick calibration stored");
        }
        break;
    default:
        break;
    }
}

static void on_report(const uint8_t *packet) {
    const uint8_t *report = hid_subevent_report_get_report(packet);
    uint16_t len = hid_subevent_report_get_report_len(packet);
    if (len > 0 && report[0] == 0xA1) {  // HID DATA|INPUT transaction header
        report++;
        len--;
    }
    procon_input_t before = gamepad_input(&s_pad);
    log_setup_event(gamepad_on_report(&s_pad, report, len, time_us_64()));
    log_input_change(&before);
}

static void on_hid_event(const uint8_t *packet) {
    switch (hci_event_hid_meta_get_subevent_code(packet)) {
    case HID_SUBEVENT_INCOMING_CONNECTION: {
        bd_addr_t addr;
        hid_subevent_incoming_connection_get_address(packet, addr);
        uint16_t cid = hid_subevent_incoming_connection_get_hid_cid(packet);
        if (s_state == BT_CONNECTED || s_state == BT_CONNECTING) {
            log_printf("bt: %s wants to connect, but a controller is already in use", bd_addr_to_str(addr));
            hid_host_decline_connection(cid);
        } else if (is_paired(addr) || s_pair_until_us) {
            if (s_inquiry_active) {
                gap_inquiry_stop();
            }
            s_state = BT_CONNECTING;
            s_incoming_us = time_us_64();
            hid_host_accept_connection(cid, HID_PROTOCOL_MODE_REPORT);
        } else {
            log_printf("bt: %s isn't paired; declined (open a pairing window to pair it)", bd_addr_to_str(addr));
            hid_host_decline_connection(cid);
        }
        break;
    }
    case HID_SUBEVENT_CONNECTION_OPENED:
        on_connection_opened(packet);
        break;
    case HID_SUBEVENT_REPORT:
        if (s_state == BT_CONNECTED && hid_subevent_report_get_hid_cid(packet) == s_cid) {
            on_report(packet);
        }
        break;
    case HID_SUBEVENT_CONNECTION_CLOSED:
        if (hid_subevent_connection_closed_get_hid_cid(packet) == s_cid) {
            log_printf("bt: controller %s disconnected", bd_addr_to_str(s_addr));
            gamepad_disconnected(&s_pad);
            s_cid = 0;
            s_state = BT_IDLE;
            s_incoming_us = 0;
            if (s_pair_until_us) {
                start_inquiry();
            }
        }
        break;
    default:
        break;
    }
}

static void on_inquiry_complete(void) {
    s_inquiry_active = false;
    if (s_state != BT_INQUIRY) {
        return;  // an incoming connection took over
    }
    if (s_found) {
        log_printf("bt: connecting to %s", bd_addr_to_str(s_found_addr));
        uint8_t status = hid_host_connect(s_found_addr, HID_PROTOCOL_MODE_REPORT, &s_cid);
        if (status == ERROR_CODE_SUCCESS) {
            s_state = BT_CONNECTING;
            return;
        }
        log_printf("bt: connect failed to start (0x%02x)", status);
    }
    if (s_pair_until_us) {
        start_inquiry();
    } else {
        s_state = BT_IDLE;
    }
}

// A gamepad by its Class of Device, or by name: a real Pro Controller is found either way.
static bool inquiry_is_gamepad(const uint8_t *packet) {
    if (gamepad_cod_matches(gap_event_inquiry_result_get_class_of_device(packet))) {
        return true;
    }
    static const char NAME[] = "Pro Controller";
    return gap_event_inquiry_result_get_name_available(packet) &&
           gap_event_inquiry_result_get_name_len(packet) >= sizeof(NAME) - 1 &&
           memcmp(gap_event_inquiry_result_get_name(packet), NAME, sizeof(NAME) - 1) == 0;
}

static void packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size) {
    (void)channel;
    (void)size;
    if (packet_type != HCI_EVENT_PACKET) {
        return;
    }
    bd_addr_t addr;
    switch (hci_event_packet_get_type(packet)) {
    case BTSTACK_EVENT_STATE:
        if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING && s_state == BT_OFF) {
            gap_local_bd_addr(addr);
            s_state = BT_IDLE;
            bool paired = any_link_keys();
            log_printf("bt: ready, address %s, %s", bd_addr_to_str(addr),
                       paired ? "waiting for a paired controller" : "nothing paired yet");
            if (s_pair_request_s) {
                open_pairing(s_pair_request_s);
            } else if (!paired) {
                open_pairing(BT_AUTO_PAIR_S);
            }
            s_pair_request_s = 0;
        }
        break;
    case GAP_EVENT_INQUIRY_RESULT:
        gap_event_inquiry_result_get_bd_addr(packet, addr);
        if (!s_found && inquiry_is_gamepad(packet)) {
            s_found = true;
            bd_addr_copy(s_found_addr, addr);
            log_printf("bt: found a controller: %s (class 0x%06lx)", bd_addr_to_str(addr),
                       (unsigned long)gap_event_inquiry_result_get_class_of_device(packet));
            gap_inquiry_stop();  // GAP_EVENT_INQUIRY_COMPLETE follows
        }
        break;
    case GAP_EVENT_INQUIRY_COMPLETE:
        on_inquiry_complete();
        break;
    case HCI_EVENT_PIN_CODE_REQUEST:  // legacy pairing (pre-2.1 controllers)
        hci_event_pin_code_request_get_bd_addr(packet, addr);
        gap_pin_code_response(addr, "0000");
        break;
    case HCI_EVENT_USER_CONFIRMATION_REQUEST:  // Secure Simple Pairing, "just works"
        hci_event_user_confirmation_request_get_bd_addr(packet, addr);
        gap_ssp_confirmation_response(addr);
        break;
    case GAP_EVENT_PAIRING_COMPLETE: {
        gap_event_pairing_complete_get_bd_addr(packet, addr);
        uint8_t status = gap_event_pairing_complete_get_status(packet);
        if (status == ERROR_CODE_SUCCESS) {
            log_printf("bt: paired with %s (remembered)", bd_addr_to_str(addr));
        } else {
            log_printf("bt: pairing with %s failed (0x%02x)", bd_addr_to_str(addr), status);
        }
        break;
    }
    case HCI_EVENT_HID_META:
        on_hid_event(packet);
        break;
    default:
        break;
    }
}

static void bt_setup(void) {
    l2cap_init();
    hid_host_init(s_hid_descriptor, sizeof(s_hid_descriptor));
    hid_host_register_packet_handler(packet_handler);
    s_hci_reg.callback = packet_handler;
    hci_add_event_handler(&s_hci_reg);

    gap_set_local_name("ns-controller 00:00:00:00:00:00");  // BTstack fills in our address
    gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_ROLE_SWITCH);  // no sniff mode: latency matters
    hci_set_master_slave_policy(HCI_ROLE_MASTER);
    gap_discoverable_control(0);  // controllers find their host by address; nobody needs to discover us
    gap_connectable_control(1);  // ...but paired controllers must be able to page us
    gamepad_disconnected(&s_pad);
    if (hci_power_control(HCI_POWER_ON) != 0) {
        log_printf("bt: radio didn't power on");
    }
}

static void take_requests(void) {
    uint32_t pair = __atomic_exchange_n(&s_pair_req, 0, __ATOMIC_ACQ_REL);
    if (pair & PAIR_REQ_SET) {
        uint8_t seconds = (uint8_t)pair;
        if (seconds == 0) {
            s_pair_request_s = 0;
            end_pairing("stopped");
        } else if (s_state == BT_OFF) {
            s_pair_request_s = seconds;
        } else {
            open_pairing(seconds);
        }
    }
    if (__atomic_exchange_n(&s_forget_req, false, __ATOMIC_ACQ_REL)) {
        end_pairing("forgetting controllers");
        if (s_cid) {
            hid_host_disconnect(s_cid);
        }
        gap_delete_all_link_keys();
        log_printf("bt: forgot all paired controllers");
    }
}

static void log_window(uint64_t now_us) {
    gamepad_window_t w = gamepad_take_window(&s_pad);
    uint32_t ms = (uint32_t)((now_us - s_window_start_us) / 1000);
    log_printf("bt: %lu s window: %lu reports (%lu Hz, %lu simple), gap min %lu max %lu us, bt poll max %lu us",
               (unsigned long)(ms / 1000), (unsigned long)w.reports,
               (unsigned long)(ms ? w.reports * 1000u / ms : 0), (unsigned long)w.simple,
               (unsigned long)w.gap_min_us, (unsigned long)w.gap_max_us, (unsigned long)s_poll_max_us);
    s_window_start_us = now_us;
    s_poll_max_us = 0;
}

static void controller_task(uint64_t now_us) {
    procon_input_t before = gamepad_input(&s_pad);
    size_t n = gamepad_poll(&s_pad, now_us, s_out);
    if (memcmp(&before, &s_pad.input, sizeof(before)) != 0) {
        log_printf("bt: no report for %u ms; controller input released", GAMEPAD_STALE_US / 1000);
    }
    if (!s_setup_logged && gamepad_setup_done(&s_pad)) {
        s_setup_logged = true;
        log_printf("bt: controller ready (%lu ms after it paged us)",
                   (unsigned long)((now_us - s_incoming_us) / 1000));
    }
    if (now_us - s_window_start_us >= WINDOW_US) {
        log_window(now_us);
    }
    if (n && hid_host_send_report(s_cid, 0x01, s_out, (uint16_t)n) != ERROR_CODE_SUCCESS) {
        gamepad_send_failed(&s_pad);
    }
}

static void publish(void) {
    bt_shared_t st = {0};
    st.input = gamepad_input(&s_pad);
    st.connected = s_state == BT_CONNECTED;
    st.pairing = s_pair_until_us != 0 || s_pair_request_s != 0;
    st.heartbeat = ++s_heartbeat;
    bt_shared_write(&s_shared, &st);
}

static void core1_main(void) {
    multicore_lockout_victim_init();  // core 0 may park us while it reads BOOTSEL
    bool ok = cyw43_arch_init() == 0;
    if (ok) {
        bt_setup();
    } else {
        log_printf("bt: the wireless chip didn't start; no Bluetooth or LED");
    }
    bool led = false;
    while (true) {
        if (ok) {
            uint64_t start_us = time_us_64();
            cyw43_arch_poll();  // runs BTstack (poll mode): every callback above happens in here
            uint64_t now_us = time_us_64();
            uint32_t poll_us = (uint32_t)(now_us - start_us);
            if (poll_us > s_poll_max_us) {
                s_poll_max_us = poll_us;
            }
            take_requests();
            if (s_pair_until_us && now_us > s_pair_until_us) {
                end_pairing("timed out; nothing found");
            }
            if (s_state == BT_CONNECTED) {
                controller_task(now_us);
            }
            bool want = __atomic_load_n(&s_led_wish, __ATOMIC_RELAXED);
            if (want != led) {
                led = want;
                cyw43_arch_gpio_put(CYW43_WL_GPIO_LED_PIN, led);
            }
        }
        publish();
        if (ok) {
            cyw43_arch_wait_for_work_until(make_timeout_time_ms(1));  // wakes early when the radio has work
        } else {
            sleep_ms(1);
        }
    }
}

// ---- core 0 API ------------------------------------------------------------------------------------------

bool bt_host_init(void) {
    multicore_lockout_victim_init();  // link-key writes on core 1 (flash_safe_execute) park this core
    multicore_launch_core1_with_stack(core1_main, s_core1_stack, sizeof(s_core1_stack));
    s_started = true;
    return true;
}

void bt_host_task(uint64_t now_us) {
    log_poll();
    if (!s_started) {
        return;
    }
    // Count only time this core was running: a flash write on core 1 (pairing, forget) pauses both cores, and that
    // gap mustn't look like core 1 hanging. Normal passes take 1-2 ms.
    uint64_t pass_us = s_last_task_us ? now_us - s_last_task_us : 0;
    s_last_task_us = now_us;
    uint32_t last_hb = s_snap.heartbeat;
    bt_shared_read(&s_shared, &s_snap);
    if (s_snap.heartbeat != last_hb) {
        s_hb_quiet_us = 0;
        s_hb_started = true;
        if (s_hb_stalled) {
            s_hb_stalled = false;
            log_printf("bt: core 1 running again");
        }
    } else if (s_hb_started) {
        if (pass_us <= PASS_MAX_US) {
            s_hb_quiet_us += (uint32_t)pass_us;
        }
        if (s_hb_quiet_us > GAMEPAD_STALE_US && !s_hb_stalled) {
            s_hb_stalled = true;
            log_printf("bt: core 1 stopped for over %u ms; controller input released (USB side keeps running)",
                       GAMEPAD_STALE_US / 1000);
        }
    }
    if (s_hb_stalled) {
        s_snap.input = NEUTRAL;  // a held button can't stick because core 1 hung
    }
}

bool bt_host_pair(uint8_t seconds) {
    __atomic_store_n(&s_pair_req, PAIR_REQ_SET | seconds, __ATOMIC_RELEASE);
    return true;
}

bool bt_host_forget(void) {
    __atomic_store_n(&s_forget_req, true, __ATOMIC_RELEASE);
    return true;
}

bool bt_host_connected(void) {
    return s_snap.connected;
}

bool bt_host_pairing(void) {
    uint32_t req = __atomic_load_n(&s_pair_req, __ATOMIC_ACQUIRE);
    if (req & PAIR_REQ_SET) {
        return (uint8_t)req != 0;  // not taken by core 1 yet
    }
    return s_snap.pairing;
}

procon_input_t bt_host_input(void) {
    return s_snap.input;
}

void bt_host_set_led(bool on) {
    __atomic_store_n(&s_led_wish, on, __ATOMIC_RELAXED);
}

bool bt_host_pause(void) {
    return multicore_lockout_victim_is_initialized(1) && multicore_lockout_start_timeout_us(LOCKOUT_US);
}

void bt_host_resume(void) {
    multicore_lockout_end_timeout_us(LOCKOUT_US);
}

#else  // no radio on this board

#include "log.h"

static const procon_input_t NEUTRAL = {0, PROCON_STICK_CENTER, PROCON_STICK_CENTER, PROCON_STICK_CENTER,
                                       PROCON_STICK_CENTER};

bool bt_host_init(void) {
    return false;
}
void bt_host_task(uint64_t now_us) {
    (void)now_us;
    log_poll();
}
bool bt_host_pair(uint8_t seconds) {
    (void)seconds;
    return false;
}
bool bt_host_forget(void) {
    return false;
}
bool bt_host_connected(void) {
    return false;
}
bool bt_host_pairing(void) {
    return false;
}
procon_input_t bt_host_input(void) {
    return NEUTRAL;
}
void bt_host_set_led(bool on) {
    (void)on;
}
bool bt_host_pause(void) {
    return true;
}
void bt_host_resume(void) {
}

#endif
