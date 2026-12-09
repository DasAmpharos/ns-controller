// Log lines go to a sink set by main (LOG frames on the brain link). Formatting never blocks.
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef void (*log_sink_t)(const char *line, size_t len);

void log_init(log_sink_t sink);
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void log_hex(const char *label, const uint8_t *buf, uint16_t len);

// Forward lines queued by core 1 to the sink. Call from the core that owns the sink (core 0) every loop; does
// nothing in builds without a second logging core.
void log_poll(void);
// Lines core 1 dropped because the queue was full (NS_BT_HOST builds only).
uint32_t log_dropped(void);
