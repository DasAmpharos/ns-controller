// Log lines go to a sink set by main (LOG frames on the brain link). Formatting never blocks.
//
// The sink belongs to core 0. In Bluetooth builds core 1 logs too: its lines go into a small queue instead, and
// core 0 forwards them from log_poll(). A full queue drops the line (counted by log_dropped()).
#pragma once

#include <stddef.h>
#include <stdint.h>

typedef void (*log_sink_t)(const char *line, size_t len);

void log_init(log_sink_t sink);
void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void log_hex(const char *label, const uint8_t *buf, uint16_t len);

// Core 0, every loop: forward the lines core 1 queued. Does nothing in builds without Bluetooth.
void log_poll(void);
// Lines core 1 dropped because the queue was full (always 0 without Bluetooth).
uint32_t log_dropped(void);
