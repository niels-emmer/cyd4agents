#pragma once

// Status LED on the RGB pins (active low). Init after the display, which owns LEDC timer 0.
typedef enum {
    CYD_STATUS_IDLE = 0,      // no host link
    CYD_STATUS_CONNECTED,     // session up
    CYD_STATUS_ERROR,         // last operation failed
} cyd_status_t;

void cyd_status_init(void);
void cyd_status_set(cyd_status_t status);
