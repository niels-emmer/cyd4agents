#pragma once

#include <stdint.h>

// Status LED on the RGB pins (active low). Init after the display, which owns LEDC timer 0.
typedef enum {
    CYD_STATUS_IDLE = 0,      // no host link
    CYD_STATUS_CONNECTED,     // session up
    CYD_STATUS_ERROR,         // last operation failed
} cyd_status_t;

// cyd_status_init also restores the persisted backlight brightness (F7); call it after the display
// is up so the backlight channel exists.
void cyd_status_init(void);
void cyd_status_set(cyd_status_t status);

// Persist/restore the backlight percent in NVS. `save` clamps; `load` returns 100 when unset.
void cyd_status_brightness_save(uint8_t percent);
uint8_t cyd_status_brightness_load(void);

// Pure helper (host-tested): clamp any value into the valid 0..100 backlight range.
static inline uint8_t cyd_status_clamp_percent(long percent) {
    if (percent < 0) return 0;
    if (percent > 100) return 100;
    return (uint8_t)percent;
}
