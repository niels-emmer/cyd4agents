#pragma once

#include "esp_err.h"
#include "lvgl.h"

// Initialises SPI3 and the XPT2046 on its own bus, then registers an LVGL pointer indev.
esp_err_t cyd_touch_init(void);

// Registers the indev against a display (call after the display exists).
void cyd_touch_attach(lv_display_t *display);

// Latest raw ADC pair, for calibration runs. Returns false if no sample has been taken.
bool cyd_touch_last_raw(int *x, int *y);
