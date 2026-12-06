// Development-only framebuffer capture without a full framebuffer.
//
// A 320x240 RGB565 frame is 150 KB and this board has no PSRAM, so lv_snapshot does not fit. The
// display flush callback is wrapped instead: during a capture each flushed band is converted from
// LVGL's native little-endian RGB565 to RGB888 and handed to a writer (the HTTP chunk sender). This
// is how a human or an agent can see exactly what the renderer produced without a camera.
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
#include "lvgl.h"

typedef void (*cyd_capture_write_t)(const uint8_t *data, size_t len);

void cyd_capture_init(lv_display_t *display);

// Forces a full refresh and streams the frame as RGB888 bytes (row-major, 320x240x3). Call without
// the LVGL lock held; it takes the lock itself.
esp_err_t cyd_capture_stream(cyd_capture_write_t write);
