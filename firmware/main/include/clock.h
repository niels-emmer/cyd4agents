// Wall-clock helpers for device-stamped content (message rows).
//
// The board has no battery-backed RTC: SNTP sets the system clock after WiFi joins, and the helpers
// below report 0 until the clock is plausible. Host tests stub these via tests/stubs/clock_stub.h.
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

// 2024-01-01T00:00:00Z: anything earlier is the unsynchronised boot clock, not a real wall time.
#define CYD_CLOCK_MIN_EPOCH 1704067200u

// Starts SNTP (pool.ntp.org) once; safe to call again. Device build: call only after the station
// has an IP (the heartbeat does this once WiFi connects) so the first request does not race DHCP.
// Host builds link a no-op stub.
esp_err_t cyd_clock_start(void);

// Seconds since the Unix epoch (UTC), or 0 while the device clock is unsynchronised.
uint32_t cyd_clock_epoch(void);
bool cyd_clock_synced(void);
