// State shared between the two cores in Bluetooth-host builds: core 1 (BTstack) publishes the controller's
// input, core 0 (USB, brain link) reads it. A seqlock, so neither side ever blocks.
//
// Hardware-free: plain C11 atomics, no Pico SDK includes, so it builds in the host tests.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "procon.h"

typedef enum {
    BT_PHASE_OFF,
    BT_PHASE_INIT,  // CYW43 / BTstack starting
    BT_PHASE_IDLE,  // connectable, waiting for the controller (or for a pair request)
    BT_PHASE_PAIRING,  // inquiry running, looking for a gamepad
    BT_PHASE_CONNECTING,  // L2CAP / SDP to the controller in progress
    BT_PHASE_HANDSHAKE,  // Pro Controller subcommands (device info, calibration, report mode, LED)
    BT_PHASE_READY,  // 0x30 reports are flowing
    BT_PHASE_FAILED,  // handshake gave up; the link is being dropped
} bt_phase_t;

typedef struct {
    uint32_t seq;  // odd while the writer is mid-update
    procon_input_t input;  // latest decoded input (neutral when not READY)
    uint8_t phase;  // bt_phase_t
    uint8_t battery;  // high nibble of report byte 2 (8 = full ... 0 = empty; bit 0 = charging)
    uint16_t pad;
    uint32_t reports;  // 0x30 reports received since boot
    uint32_t last_report_ms;  // time of the latest report (ms since boot)
} bt_state_t;

_Static_assert(sizeof(bt_state_t) % 4 == 0, "bt_state_t is copied as 32-bit words");

// Single writer (core 1). `s->seq` is advanced by the writer; the rest of `*in` is copied word by word.
static inline void bt_state_write(bt_state_t *s, const bt_state_t *in) {
    uint32_t seq = __atomic_load_n(&s->seq, __ATOMIC_RELAXED);
    __atomic_store_n(&s->seq, seq + 1, __ATOMIC_RELAXED);  // odd: update in progress
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    uint32_t *dst = (uint32_t *)s;
    const uint32_t *src = (const uint32_t *)in;
    for (unsigned i = 1; i < sizeof(*s) / 4; i++) {  // word 0 is seq
        __atomic_store_n(&dst[i], src[i], __ATOMIC_RELAXED);
    }
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    __atomic_store_n(&s->seq, seq + 2, __ATOMIC_RELAXED);
}

// Any reader (core 0). Retries while the writer is mid-update; `out->seq` ends up even.
static inline void bt_state_read(const bt_state_t *s, bt_state_t *out) {
    uint32_t *dst = (uint32_t *)out;
    const uint32_t *src = (const uint32_t *)s;
    for (;;) {
        uint32_t seq1 = __atomic_load_n(&s->seq, __ATOMIC_RELAXED);
        if (seq1 & 1) {
            continue;
        }
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        for (unsigned i = 1; i < sizeof(*s) / 4; i++) {
            dst[i] = __atomic_load_n(&src[i], __ATOMIC_RELAXED);
        }
        __atomic_thread_fence(__ATOMIC_SEQ_CST);
        if (__atomic_load_n(&s->seq, __ATOMIC_RELAXED) == seq1) {
            dst[0] = seq1;
            return;
        }
    }
}
