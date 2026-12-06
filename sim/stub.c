/**
 * Host stand-ins for the platform calls the firmware UI makes, so the simulator compiles the *same*
 * ui.c the device runs. Nothing here is logic: each function either forwards to libc or reports that
 * the platform is not in the way.
 *
 * FreeRTOS/ESP-IDF time and semaphore stubs are reused from tests/stubs (the host test doubles); this
 * file only adds the esp_lvgl_port lock that tests do not need.
 */
#include <stdbool.h>
#include <stdint.h>

/* On the device this serialises LVGL access against the refresh task. The simulator is
 * single-threaded, so the lock always succeeds. */
bool lvgl_port_lock(uint32_t timeout_ms) {
    (void)timeout_ms;
    return true;
}

void lvgl_port_unlock(void) {}
