// State core 1 (Bluetooth) publishes for core 0 (USB, brain link): the controller's input and a few flags.
// A seqlock, so neither core ever waits for the other.
//
// Hardware-free: plain GCC atomics, no Pico SDK includes, so it builds in the host tests.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "procon.h"

typedef struct {
    uint32_t seq;  // odd while the writer is mid-update
    procon_input_t input;  // the controller's input, neutral when none is connected
    uint8_t connected;  // a controller is connected
    uint8_t pairing;  // a pairing window is open (or asked for before the radio came up)
    uint16_t reserved;
    uint32_t heartbeat;  // advanced on every pass of core 1's loop
} bt_shared_t;

_Static_assert(sizeof(bt_shared_t) % 4 == 0, "bt_shared_t is copied as 32-bit words");

// Single writer (core 1). `in->seq` is ignored; the rest of `*in` is copied word by word.
static inline void bt_shared_write(bt_shared_t *s, const bt_shared_t *in) {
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
static inline void bt_shared_read(const bt_shared_t *s, bt_shared_t *out) {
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
