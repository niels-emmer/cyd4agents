#pragma once

#include <stdbool.h>

#include "model.h"
#include "ui.h"

// Compiled-in screens: the device always has something useful to show with no network and no agent.
void cyd_app_show_welcome(bool already_locked);
void cyd_app_show_ready(bool already_locked);

// Executed from the UI's tap handlers (from_lvgl=true) and from REST/MCP actions.
void cyd_app_action(const cyd_row_t *row, cyd_row_part_t part, bool from_lvgl);

// Registers the action, thermostat and scene callbacks with the renderer. Call after cyd_ui_init().
void cyd_app_register_ui(void);

// True while the welcome screen (as opposed to a ready or agent-pushed screen) is showing.
bool cyd_app_showing_welcome(void);

// Development/test hook: run a row action from the LVGL task, as a tap would.
bool cyd_app_click_deferred(const char *row_id);

// An agent replaced the screen: stop updating the compiled ready screen's fields.
void cyd_app_mark_agent_screen(void);
