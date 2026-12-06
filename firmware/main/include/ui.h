#pragma once

#include <stdbool.h>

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

typedef struct {
    bool wifi;
    char ip[16];
    bool ha;
    int heap_kb;
} cyd_ui_status_t;

// row is a copy; part distinguishes a stepper's minus/plus from a whole-row tap.
// from_lvgl is true when the UI already holds the LVGL lock (a tap handler).
typedef void (*cyd_ui_action_cb_t)(const cyd_row_t *row, cyd_row_part_t part, bool from_lvgl);

void cyd_ui_init(void);
void cyd_ui_set_action_cb(cyd_ui_action_cb_t cb);
void cyd_ui_set_status(const cyd_ui_status_t *status);

// Redraws from the model. Pass already_locked=true only from inside an LVGL event handler.
void cyd_ui_sync(bool already_locked);
