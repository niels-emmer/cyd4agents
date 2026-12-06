#pragma once

#include "esp_err.h"
#include "lvgl.h"

// Initialises SPI2 + ILI9341 + the LVGL port, turns the backlight on, and starts the LVGL task.
esp_err_t cyd_display_init(void);

// The display created by esp_lvgl_port; used to attach the touch indev.
lv_display_t *cyd_display_get(void);

void cyd_display_backlight(uint8_t percent);

// Writes MADCTL (0x36) directly. Used by the orientation probe: five candidates are cycled on screen
// so a human can say which one is upright and full width, which is faster than deriving it.
void cyd_display_set_madctl(uint8_t value);
