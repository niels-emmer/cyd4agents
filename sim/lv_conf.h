/**
 * LVGL configuration for the host simulator.
 *
 * Deliberately partial: `lv_conf_internal.h` fills in every option this file omits, so only what
 * must match the device is overridden here. Anything set here that the device does *not* set would
 * show up as a difference between the panel and the reference PNG, which defeats the point.
 *
 * The device's values live in `firmware/sdkconfig.defaults` (the `CONFIG_LV_*` lines).
 */
#ifndef LV_CONF_H
#define LV_CONF_H

/* The panel is 16-bit RGB565. */
#define LV_COLOR_DEPTH 16
#define LV_USE_OS LV_OS_NONE

/* The fonts the firmware bakes in (sdkconfig: MONTSERRAT 10 / 12 / 14 / 20 / 28). 12 is the ask-modal
 * question, 14 the labels, 20/28 the row values. All are enabled so the simulator matches the image
 * the device can draw. */
#define LV_FONT_MONTSERRAT_10 1
#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_28 1
#define LV_FONT_DEFAULT &lv_font_montserrat_20

/* Quiet on the host: the simulator's output is a PNG, not a log stream. */
#define LV_USE_LOG 0
#define LV_USE_ASSERT_NULL 0
#define LV_USE_ASSERT_MALLOC 0

/* Widgets the renderer creates: screen/objects, labels, a spinner for presence. */
#define LV_USE_LABEL 1
#define LV_USE_SPINNER 1
#define LV_USE_THEME_DEFAULT 1

/* A full 320x240 buffer on the host: the device's 20-line partial buffer is a RAM constraint, not a
 * visual one, and the flush path is what the simulator exercises. */
#define LV_MEM_SIZE (256 * 1024U)

#endif /* LV_CONF_H */
