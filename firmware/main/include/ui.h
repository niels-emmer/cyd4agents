#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "model.h"

// Optional chrome: the bottom status strip already carries live context, so the
// title bar is off by default and its 30 px go to the rows. Set
// CYD_UI_TITLE_BAR to 1 (here or in the build flags) to render the title again.
#ifndef CYD_UI_TITLE_BAR
#define CYD_UI_TITLE_BAR 0
#endif

typedef enum {
    CYD_PART_WHOLE = 0,
    CYD_PART_MINUS = 1,
    CYD_PART_PLUS = 2,
} cyd_row_part_t;

// The live facts the status strip and the status modal read. `refresh_status()` in app_main fills
// this every heartbeat; wifi/ha/heap drive the strip, the rest is only shown when the modal opens.
typedef struct {
    bool wifi;
    char ip[16];
    char hostname[33];
    bool ha;
    int heap_kb;
    char ssid[33];
    uint32_t uptime_sec;
    int free_block_kb;
    char fw[16];
    char ha_url[97];
    // Fixed local UTC offset from the display policy, for the clock row (0 = UTC).
    int16_t tz_offset_min;
} cyd_ui_status_t;

// row is a copy; part distinguishes a stepper's minus/plus from a whole-row tap.
// from_lvgl is true when the UI already holds the LVGL lock (a tap handler).
typedef void (*cyd_ui_action_cb_t)(const cyd_row_t *row, cyd_row_part_t part, bool from_lvgl);

// A thermostat Apply. The renderer owns the modal; the action layer applies the optimistic model
// update and queues the HA call (it must not block the LVGL task). `row` is the snapshot the modal
// was opened with; `target_m` is the clamped choice in thousandths.
typedef void (*cyd_ui_climate_cb_t)(const cyd_row_t *row, int32_t target_m, bool from_lvgl);
// A scene_bar button tap. The action layer queues scene.turn_on (and may raise a deferred toast on
// error); it must not block the LVGL task.
typedef void (*cyd_ui_scene_cb_t)(const char *entity, bool from_lvgl);
// An entity sheet button. `action` is an index into cyd_entity_actions() for the row; the action
// layer maps it to one fixed HA service, writes the optimistic state and queues cyd_ha_call_async.
// It must not block the LVGL task (I16).
typedef void (*cyd_ui_entity_cb_t)(const cyd_row_t *row, int action, bool from_lvgl);
// A timer sheet button. `op` is a cyd_timer_op_t (START/PAUSE/RESET); the action layer updates the
// model timer (RAM-only state) and emits an event. It must not block the LVGL task.
typedef void (*cyd_ui_timer_cb_t)(const cyd_row_t *row, int op, bool from_lvgl);

void cyd_ui_init(void);
void cyd_ui_set_action_cb(cyd_ui_action_cb_t cb);
void cyd_ui_set_climate_cb(cyd_ui_climate_cb_t cb);
void cyd_ui_set_scene_cb(cyd_ui_scene_cb_t cb);
void cyd_ui_set_entity_cb(cyd_ui_entity_cb_t cb);
void cyd_ui_set_timer_cb(cyd_ui_timer_cb_t cb);
void cyd_ui_set_status(const cyd_ui_status_t *status);
// Display-policy theme override (quiet/night hours): while active the renderer uses `theme`
// instead of the screen document's preset, until cleared with active=false. Takes the LVGL lock
// itself (safe from the heartbeat task); returns false when the lock could not be taken, so the
// caller can retry on its next tick.
bool cyd_ui_set_theme_override(bool active, cyd_theme_t theme);

// Redraws from the model. Pass already_locked=true only from inside an LVGL event handler.
// The call is gated by a change signature: when the model, status strip, prompt/alert/presence or a
// modal state did not change, it returns without touching widgets (so the 2 s heartbeat cannot
// flicker a static message).
void cyd_ui_sync(bool already_locked);

// Modal controls (the LVGL lock must already be held; used by tap handlers and /debug/click).
void cyd_ui_open_climate_modal(const cyd_row_t *row);
void cyd_ui_open_status_modal(void);
void cyd_ui_close_status_modal(void);
// Opens the domain-appropriate entity sheet for an `entity` row (the LVGL lock must be held).
void cyd_ui_open_entity_modal(const cyd_row_t *row);
// Opens the full-content sheet for a `message` row (sender/timestamp header, scrollable text).
void cyd_ui_open_message_modal(const cyd_row_t *row);
// Opens the Start/Pause/Reset sheet for a `timer` row (the LVGL lock must be held).
void cyd_ui_open_timer_modal(const cyd_row_t *row);
// Show a short bottom toast (auto-clears on a later sync). The LVGL lock must already be held; used
// by tap handlers and /debug/click.
void cyd_ui_toast(const char *text, cyd_tone_t tone);
// Thread-safe toast request for a task that is not the LVGL task (the HA worker): copies the text
// and defers the render to the LVGL task. Never touches LVGL from the caller's thread.
void cyd_ui_toast_async(const char *text, cyd_tone_t tone);
// Development hook for /debug/click: handles the thermostat and status-modal pseudo ids.
// Returns true when the id was consumed. Holds the lock via cyd_ui_sync(true).
bool cyd_ui_debug_control(const char *action);
