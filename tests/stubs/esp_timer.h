// Host-test stand-in for esp_timer_get_time(): a controllable monotonic microsecond clock.
#pragma once

#include <stdint.h>

int64_t esp_timer_get_time(void);

// Test-only: advance the clock and reset it between cases.
void stub_advance_us(int64_t delta_us);
void stub_reset_clock(void);
