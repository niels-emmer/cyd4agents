/**
 * Host stand-in for the one esp_lvgl_port function pair ui.c calls.
 *
 * On the device the LVGL port serialises access against its refresh task. The simulator is
 * single-threaded, so the lock always succeeds and the unlock is a no-op. The real definitions live
 * in sim/stub.c.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

bool lvgl_port_lock(uint32_t timeout_ms);
void lvgl_port_unlock(void);
