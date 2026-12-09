#include "log.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>

#include "pico/time.h"
#include "procon.h"

#define LINE_LEN 200

#if NSC_BLUETOOTH
#include "pico/platform.h"

// Core 1 (Bluetooth) must not call the sink: serial_write() has a single producer, core 0. Core 1 formats into a
// single-producer / single-consumer ring instead and core 0 forwards the lines from log_poll(). Full ring: drop.
#define QUEUE_SLOTS 16
static char s_queue[QUEUE_SLOTS][LINE_LEN];
static uint8_t s_queue_len[QUEUE_SLOTS];
static uint32_t s_queue_head;  // written by core 1
static uint32_t s_queue_tail;  // written by core 0
static volatile uint32_t s_queue_dropped;
#endif

static log_sink_t s_sink;

void log_init(log_sink_t sink) {
    s_sink = sink;
}

static void vlog(const char *fmt, va_list ap) {
    if (!s_sink) {
        return;
    }
    char local[LINE_LEN];
    char *line = local;
#if NSC_BLUETOOTH
    const bool core1 = get_core_num() == 1;
    uint32_t head = 0;
    if (core1) {
        head = __atomic_load_n(&s_queue_head, __ATOMIC_RELAXED);
        if (head - __atomic_load_n(&s_queue_tail, __ATOMIC_ACQUIRE) >= QUEUE_SLOTS) {
            s_queue_dropped++;
            return;
        }
        line = s_queue[head % QUEUE_SLOTS];
    }
#endif
    uint32_t ms = to_ms_since_boot(get_absolute_time());
    int n = snprintf(line, LINE_LEN, "%6lu.%03lu ", (unsigned long)(ms / 1000), (unsigned long)(ms % 1000));
    int m = vsnprintf(line + n, LINE_LEN - (size_t)n, fmt, ap);
    if (m < 0) {
        return;
    }
    n += m;
    if (n > LINE_LEN - 1) {
        n = LINE_LEN - 1;
    }
#if NSC_BLUETOOTH
    if (core1) {
        s_queue_len[head % QUEUE_SLOTS] = (uint8_t)n;
        __atomic_store_n(&s_queue_head, head + 1, __ATOMIC_RELEASE);
        return;
    }
#endif
    s_sink(line, (size_t)n);
}

void log_printf(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vlog(fmt, ap);
    va_end(ap);
}

void procon_log(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    vlog(fmt, ap);
    va_end(ap);
}

void log_hex(const char *label, const uint8_t *buf, uint16_t len) {
    char hex[3 * 24 + 1];
    uint16_t n = len > 24 ? 24 : len;
    for (uint16_t i = 0; i < n; i++) {
        snprintf(hex + 3 * i, 4, "%02x ", buf[i]);
    }
    hex[3 * n] = '\0';
    log_printf("%s [%u] %s%s", label, len, hex, len > n ? "..." : "");
}

#if NSC_BLUETOOTH
void log_poll(void) {
    uint32_t tail = s_queue_tail;
    while (tail != __atomic_load_n(&s_queue_head, __ATOMIC_ACQUIRE)) {
        if (s_sink) {
            s_sink(s_queue[tail % QUEUE_SLOTS], s_queue_len[tail % QUEUE_SLOTS]);
        }
        tail++;
        __atomic_store_n(&s_queue_tail, tail, __ATOMIC_RELEASE);
    }
}

uint32_t log_dropped(void) {
    return s_queue_dropped;
}
#else
void log_poll(void) {
}

uint32_t log_dropped(void) {
    return 0;
}
#endif
