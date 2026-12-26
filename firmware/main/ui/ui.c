#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "clock.h"
#include "entity.h"
#include "esp_lvgl_port.h"
#include "esp_log.h"
#include "events.h"
#include "lvgl.h"
#include "ui/theme.h"
#include "ui/ui_logic.h"
#include "ui/ui_sig_logic.h"

static const char *TAG = "ui";

// The simulator renders the logical layout, so it compiles with motion collapsed to its end state.
#ifndef CYD_UI_REDUCED_MOTION
#define CYD_UI_REDUCED_MOTION 0
#endif

#define MOTION(ms) (CYD_UI_REDUCED_MOTION ? 0 : (ms))
#define MS_PRESS 80
#define MS_TOGGLE 150
#define MS_FADE 120
#define MS_MODAL 180
#define MS_BANNER 180

#define TITLE_H 30
#define STATUS_DOT 8

static cyd_ui_action_cb_t s_action_cb;
static cyd_ui_status_t s_status;
static cyd_screen_t s_view;
static cyd_theme_t s_theme = (cyd_theme_t)-1;
// Display-policy theme override (quiet/night hours): when active the renderer uses this preset
// instead of the screen document's `theme` until the policy clears it.
static bool s_theme_override_active;
static cyd_theme_t s_theme_override = CYD_THEME_SLATE;
static uint32_t s_struct_gen;

static lv_obj_t *s_screen;
static lv_obj_t *s_rows;
static lv_obj_t *s_strip;
static lv_obj_t *s_strip_left;
static lv_obj_t *s_strip_title;
static lv_obj_t *s_strip_dot;
static lv_obj_t *s_strip_clock;
static lv_obj_t *s_strip_offline;
static lv_obj_t *s_strip_presence;
static lv_obj_t *s_strip_spinner;
static lv_obj_t *s_strip_badge;
static lv_obj_t *s_strip_badge_count;
static lv_obj_t *s_strip_wifi;
static lv_obj_t *s_strip_ha;
static lv_obj_t *s_banner;
static lv_obj_t *s_modal;
static char s_modal_sig[48];
static char s_banner_sig[48];

// New modal/overlay state (all static: the LVGL task stack is 10 KB and a cyd_screen_t is ~5.8 KB).
static lv_obj_t *s_status_modal;
static bool s_status_modal_open;
static uint32_t s_status_modal_sig;
// The three rows whose values change every heartbeat; refreshed in place so the whole sheet is not
// deleted and rebuilt on a timer (M7, no flicker loop).
static lv_obj_t *s_status_fw_value;
static lv_obj_t *s_status_uptime_value;
static lv_obj_t *s_status_heap_value;
static lv_obj_t *s_toast;
static char s_toast_text[64];
static cyd_tone_t s_toast_tone;
static uint32_t s_toast_until_ms;

// Thermostat sheet. Holds a row snapshot so Apply does not depend on the model still matching.
struct thermo_state {
    bool active;
    char row_id[CYD_ID_LEN];
    cyd_row_t row;
    int32_t target_m;
};
static struct thermo_state s_thermo;
static lv_obj_t *s_thermo_modal;
static lv_obj_t *s_thermo_target_label;
static lv_obj_t *s_thermo_minus;
static lv_obj_t *s_thermo_plus;

static cyd_ui_climate_cb_t s_climate_cb;
static cyd_ui_scene_cb_t s_scene_cb;

// Entity sheet. One card holds the domain-appropriate controls; for number/input_number that is a
// -/+ stepper over the row's range, otherwise one button per cyd_entity_actions() entry.
struct entity_state {
    bool active;
    char row_id[CYD_ID_LEN];
    cyd_row_t row;
    int32_t value_m;
    cyd_entity_action_t actions[CYD_ENTITY_OPTIONS_MAX];
    int action_count;
};
static struct entity_state s_entity;
static lv_obj_t *s_entity_modal;
static lv_obj_t *s_entity_value_label;
static lv_obj_t *s_entity_minus;
static lv_obj_t *s_entity_plus;
static cyd_ui_entity_cb_t s_entity_cb;

// Message detail sheet. Holds the row snapshot it was built from; do_sync refreshes it when the
// underlying row changes while the sheet is open.
struct message_state {
    bool active;
    char row_id[CYD_ID_LEN];
    cyd_row_t row;
};
static struct message_state s_message;
static lv_obj_t *s_message_modal;

// Timer sheet. Holds the row snapshot; Start/Pause/Reset call back into the action layer, which
// updates the RAM-only timer state. A 1 Hz LVGL timer repaints running countdowns.
struct timer_state {
    bool active;
    char row_id[CYD_ID_LEN];
    cyd_row_t row;
};
static struct timer_state s_timer;
static lv_obj_t *s_timer_modal;
static lv_obj_t *s_timer_title_label;
static lv_obj_t *s_timer_value_label;
static lv_obj_t *s_timer_state_label;
static cyd_ui_timer_cb_t s_timer_cb;
static lv_timer_t *s_countdown_timer;

// Change gate for the 2 s heartbeat. Computed from the model revision, the status strip and the
// interaction state; equal to the last built signature means "nothing to redraw".
static uint32_t s_last_sig;
static bool s_have_sig;
static uint32_t s_last_rev;
static int16_t s_last_tz;
static bool s_have_tz;

static lv_obj_t *s_row_label[CYD_MAX_ROWS];
static lv_obj_t *s_row_value[CYD_MAX_ROWS];
static lv_obj_t *s_row_dot[CYD_MAX_ROWS];
static lv_obj_t *s_row_pill[CYD_MAX_ROWS];
static lv_obj_t *s_row_knob[CYD_MAX_ROWS];
static lv_obj_t *s_row_knob_text[CYD_MAX_ROWS];
static lv_obj_t *s_climate_cur[CYD_MAX_ROWS];
static lv_obj_t *s_climate_target[CYD_MAX_ROWS];
static lv_obj_t *s_multi_label[CYD_MAX_ROWS][CYD_MULTI_ITEMS_MAX];
static lv_obj_t *s_multi_value[CYD_MAX_ROWS][CYD_MULTI_ITEMS_MAX];
static lv_obj_t *s_msg_sender[CYD_MAX_ROWS];
static lv_obj_t *s_msg_text[CYD_MAX_ROWS];
static lv_obj_t *s_clock_date[CYD_MAX_ROWS];

// --- styles -------------------------------------------------------------------------------------
//
// One small static set per preset: colours, radius, borders, fonts and the two transitions the
// interaction model needs (press 80 ms, toggle 150 ms). Styles are re-initialised when the screen's
// theme changes, and the screen is rebuilt then, so no stale visual state survives a preset swap.
static lv_style_t s_st_screen;
static lv_style_t s_st_card;
static lv_style_t s_st_card_pressed;
static lv_style_t s_st_label;
static lv_style_t s_st_value;
static lv_style_t s_st_muted;
static lv_style_t s_st_accent;
static lv_style_t s_st_small;
static lv_style_t s_st_muted_small;
static lv_style_t s_st_accent_small;
static lv_style_t s_st_button;
static lv_style_t s_st_button_pressed;
static lv_style_t s_st_strip;
static lv_style_t s_st_divider;
static lv_style_t s_st_pill;
static lv_style_t s_st_pill_on;
static lv_style_t s_st_knob;
static lv_style_t s_st_knob_on;
static lv_style_t s_st_scrollbar;

static const lv_style_prop_t s_press_props[] = {LV_STYLE_BG_COLOR, LV_STYLE_TRANSLATE_Y, 0};
static const lv_style_prop_t s_toggle_props[] = {LV_STYLE_TRANSLATE_X, LV_STYLE_BG_COLOR, 0};
static lv_style_transition_dsc_t s_press_trans;
static lv_style_transition_dsc_t s_toggle_trans;

static void style_reset(lv_style_t *style) {
    lv_style_reset(style);
    lv_style_init(style);
}

static void styles_apply(cyd_theme_t theme) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(theme);
    const lv_font_t *value_font = t->value_font_px >= 28 ? &lv_font_montserrat_28
                                                         : &lv_font_montserrat_20;
    lv_style_transition_dsc_init(&s_press_trans, s_press_props, lv_anim_path_ease_out,
                                 MOTION(MS_PRESS), 0, NULL);
    lv_style_transition_dsc_init(&s_toggle_trans, s_toggle_props, lv_anim_path_ease_out,
                                 MOTION(MS_TOGGLE), 0, NULL);

    style_reset(&s_st_screen);
    lv_style_set_bg_color(&s_st_screen, lv_color_hex(t->bg));
    lv_style_set_bg_opa(&s_st_screen, LV_OPA_COVER);
    lv_style_set_text_color(&s_st_screen, lv_color_hex(t->text));

    style_reset(&s_st_card);
    lv_style_set_bg_color(&s_st_card, lv_color_hex(t->surface));
    lv_style_set_bg_opa(&s_st_card, LV_OPA_COVER);
    lv_style_set_border_width(&s_st_card, t->border_width);
    lv_style_set_border_color(&s_st_card, lv_color_hex(t->border));
    lv_style_set_radius(&s_st_card, t->radius);
    lv_style_set_pad_all(&s_st_card, 0);

    style_reset(&s_st_card_pressed);
    lv_style_set_bg_color(&s_st_card_pressed, lv_color_hex(t->surface_alt));
    lv_style_set_translate_y(&s_st_card_pressed, 1);
    lv_style_set_transition(&s_st_card_pressed, &s_press_trans);

    style_reset(&s_st_label);
    lv_style_set_text_color(&s_st_label, lv_color_hex(t->text));
    lv_style_set_text_font(&s_st_label, &lv_font_montserrat_14);

    style_reset(&s_st_value);
    lv_style_set_text_color(&s_st_value, lv_color_hex(t->text));
    lv_style_set_text_font(&s_st_value, value_font);

    style_reset(&s_st_muted);
    lv_style_set_text_color(&s_st_muted, lv_color_hex(t->text_muted));
    lv_style_set_text_font(&s_st_muted, &lv_font_montserrat_14);

    style_reset(&s_st_accent);
    lv_style_set_text_color(&s_st_accent, lv_color_hex(t->accent));
    lv_style_set_text_font(&s_st_accent, &lv_font_montserrat_14);

    style_reset(&s_st_small);
    lv_style_set_text_color(&s_st_small, lv_color_hex(t->text));
    lv_style_set_text_font(&s_st_small, &lv_font_montserrat_12);

    style_reset(&s_st_muted_small);
    lv_style_set_text_color(&s_st_muted_small, lv_color_hex(t->text_muted));
    lv_style_set_text_font(&s_st_muted_small, &lv_font_montserrat_12);

    style_reset(&s_st_accent_small);
    lv_style_set_text_color(&s_st_accent_small, lv_color_hex(t->accent));
    lv_style_set_text_font(&s_st_accent_small, &lv_font_montserrat_12);

    style_reset(&s_st_button);
    lv_style_set_bg_color(&s_st_button, lv_color_hex(t->surface_alt));
    lv_style_set_bg_opa(&s_st_button, LV_OPA_COVER);
    lv_style_set_border_width(&s_st_button, t->border_width);
    lv_style_set_border_color(&s_st_button, lv_color_hex(t->border));
    lv_style_set_radius(&s_st_button, 6);
    lv_style_set_pad_all(&s_st_button, 0);

    style_reset(&s_st_button_pressed);
    lv_style_set_bg_color(&s_st_button_pressed, lv_color_hex(t->border));
    lv_style_set_translate_y(&s_st_button_pressed, 1);
    lv_style_set_transition(&s_st_button_pressed, &s_press_trans);

    style_reset(&s_st_strip);
    lv_style_set_bg_opa(&s_st_strip, LV_OPA_TRANSP);
    lv_style_set_border_width(&s_st_strip, 1);
    lv_style_set_border_side(&s_st_strip, LV_BORDER_SIDE_TOP);
    lv_style_set_border_color(&s_st_strip, lv_color_hex(t->border));

    style_reset(&s_st_divider);
    lv_style_set_bg_color(&s_st_divider, lv_color_hex(t->border));
    lv_style_set_bg_opa(&s_st_divider, LV_OPA_COVER);

    style_reset(&s_st_pill);
    lv_style_set_bg_color(&s_st_pill, lv_color_hex(t->surface_alt));
    lv_style_set_bg_opa(&s_st_pill, LV_OPA_COVER);
    lv_style_set_border_width(&s_st_pill, 1);
    lv_style_set_border_color(&s_st_pill, lv_color_hex(t->border));
    lv_style_set_radius(&s_st_pill, LV_RADIUS_CIRCLE);
    lv_style_set_pad_all(&s_st_pill, 0);
    lv_style_set_transition(&s_st_pill, &s_toggle_trans);

    style_reset(&s_st_pill_on);
    lv_style_set_bg_color(&s_st_pill_on, lv_color_hex(t->accent));
    lv_style_set_border_color(&s_st_pill_on, lv_color_hex(t->accent));

    style_reset(&s_st_knob);
    lv_style_set_bg_color(&s_st_knob, lv_color_hex(t->text_muted));
    lv_style_set_bg_opa(&s_st_knob, LV_OPA_COVER);
    lv_style_set_radius(&s_st_knob, LV_RADIUS_CIRCLE);
    lv_style_set_pad_all(&s_st_knob, 0);
    lv_style_set_translate_x(&s_st_knob, 0);
    lv_style_set_transition(&s_st_knob, &s_toggle_trans);

    style_reset(&s_st_knob_on);
    lv_style_set_bg_color(&s_st_knob_on, lv_color_hex(t->on_accent));
    lv_style_set_translate_x(&s_st_knob_on, t->pill_width - t->knob_size - 6);

    style_reset(&s_st_scrollbar);
    lv_style_set_bg_color(&s_st_scrollbar, lv_color_hex(t->text_muted));
    lv_style_set_bg_opa(&s_st_scrollbar, LV_OPA_60);
    lv_style_set_radius(&s_st_scrollbar, 1);
    lv_style_set_width(&s_st_scrollbar, 2);
}

static uint32_t tone_color(cyd_tone_t tone) {
    return cyd_ui_tone_color(s_theme, tone);
}

static void format_milli(int32_t milli, char *out, size_t cap) {
    cyd_ui_format_milli(milli, out, cap);
}

// Remaining countdown text for a timer row: M:SS (H:MM:SS from an hour), rounded up so a running
// timer shows 0:01 until it truly reaches zero.
static void timer_value_text(const cyd_row_t *row, char *out, size_t cap) {
    const uint32_t ms = cyd_model_timer_remaining_ms(row, cyd_events_now_ms());
    cyd_ui_format_countdown((ms + 999u) / 1000u, out, cap);
}

// Local epoch for the clock row: SNTP UTC + the display policy offset, 0 while unsynced.
static uint32_t clock_local_epoch(void) {
    const uint32_t epoch = cyd_clock_epoch();
    if (epoch == 0) {
        return 0;
    }
    return (uint32_t)((int64_t)epoch + (int64_t)s_status.tz_offset_min * 60);
}

// Local epoch for the clock row and the footer: 0 while the clock is unsynced, otherwise the SNTP
// epoch with the display policy offset applied (never 0 for a synced clock, so it is a safe
// non-placeholder value to hand to the pure formatters).
static uint32_t clock_local_epoch_live(void) {
    if (cyd_clock_epoch() == 0) {
        return 0;
    }
    const uint32_t local = clock_local_epoch();
    return local == 0 ? 1 : local;
}

// Footer date-time text: "" while the clock is unsynced (never a made-up time), otherwise the
// local date/time from the same SNTP epoch and policy offset the clock row uses.
static void footer_datetime_text(char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return;
    }
    out[0] = '\0';
    const uint32_t local = clock_local_epoch_live();
    if (local == 0) {
        return;
    }
    cyd_ui_format_footer_datetime(local, out, cap);
}

// Clock row text: HH:MM plus the short date line (empty when showDate is off or the clock is unset).
static void clock_row_text(const cyd_row_t *row, char *time_out, size_t time_cap, char *date_out,
                           size_t date_cap) {
    const uint32_t local = clock_local_epoch_live();
    if (local == 0) {
        // Unsynced: the formatters render the --:-- placeholder and no date (never a guessed time).
        cyd_ui_format_hhmm(0, time_out, time_cap);
        if (date_cap > 0) date_out[0] = '\0';
        return;
    }
    cyd_ui_format_hhmm(local, time_out, time_cap);
    if (row->clock.show_date) {
        cyd_ui_format_clock_date(local, date_out, date_cap);
    } else if (date_cap > 0) {
        date_out[0] = '\0';
    }
}

static const char *timer_state_name(cyd_timer_state_t state) {
    switch (state) {
        case CYD_TIMER_RUNNING: return "Running";
        case CYD_TIMER_PAUSED: return "Paused";
        case CYD_TIMER_DONE: return "Done";
        case CYD_TIMER_IDLE:
        default: return "Idle";
    }
}

// --- animations ---------------------------------------------------------------------------------
static void anim_y_cb(void *var, int32_t value) {
    lv_obj_set_y((lv_obj_t *)var, value);
}

static void anim_x_cb(void *var, int32_t value) {
    lv_obj_set_x((lv_obj_t *)var, value);
}

static void anim_opa_cb(void *var, int32_t value) {
    lv_obj_set_style_opa((lv_obj_t *)var, (lv_opa_t)value, 0);
}

static void animate_y(lv_obj_t *obj, int32_t from, int32_t to, uint32_t ms) {
    lv_anim_delete(obj, anim_y_cb);
    if (ms == 0) {
        lv_obj_set_y(obj, to);
        return;
    }
    lv_obj_set_y(obj, from);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, obj);
    lv_anim_set_values(&anim, from, to);
    lv_anim_set_duration(&anim, ms);
    lv_anim_set_exec_cb(&anim, anim_y_cb);
    lv_anim_set_path_cb(&anim, lv_anim_path_ease_out);
    lv_anim_start(&anim);
}


static void fade_in(lv_obj_t *obj, uint32_t ms) {
    if (ms == 0) {
        return;
    }
    lv_anim_delete(obj, anim_opa_cb);
    lv_obj_set_style_opa(obj, LV_OPA_TRANSP, 0);
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, obj);
    lv_anim_set_values(&anim, LV_OPA_TRANSP, LV_OPA_COVER);
    lv_anim_set_duration(&anim, ms);
    lv_anim_set_exec_cb(&anim, anim_opa_cb);
    lv_anim_set_path_cb(&anim, lv_anim_path_linear);
    lv_anim_start(&anim);
}

// --- object helpers -----------------------------------------------------------------------------
static lv_obj_t *make_obj(lv_obj_t *parent) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_style_t *style) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    if (style != NULL) {
        lv_obj_add_style(label, style, 0);
    }
    return label;
}

static void make_row_flex(lv_obj_t *panel) {
    lv_obj_set_flex_flow(panel, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(panel, 10, 0);
    lv_obj_set_style_pad_right(panel, 10, 0);
}

static lv_obj_t *make_group(lv_obj_t *parent) {
    lv_obj_t *group = make_obj(parent);
    lv_obj_set_flex_flow(group, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(group, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(group, 6, 0);
    lv_obj_set_style_pad_all(group, 0, 0);
    lv_obj_set_style_bg_opa(group, LV_OPA_TRANSP, 0);
    return group;
}

// A leading dot + label that fills the left side of a row: the same form build_status_row() builds by
// hand (its dot tracks tone at runtime through s_row_dot). Extracted so a row type can adopt it in one
// line; the climate row is the first caller. The dot is decorative — clear CLICKABLE so it cannot
// swallow the row's tap (the whole row stays clickable and opens the sheet).
static void build_title_group(lv_obj_t *parent, int index, const char *text, uint32_t dot_rgb) {
    lv_obj_t *group = make_group(parent);
    lv_obj_set_flex_grow(group, 1);
    lv_obj_set_height(group, LV_PCT(100));

    lv_obj_t *dot = make_obj(group);
    lv_obj_set_size(dot, STATUS_DOT, STATUS_DOT);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(dot_rgb), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *label = make_label(group, text, &s_st_label);
    lv_obj_set_flex_grow(label, 1);
    lv_obj_set_height(label, 18);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    s_row_label[index] = label;
}

// --- interaction callbacks ----------------------------------------------------------------------
static void row_event_cb(lv_event_t *event) {
    if (s_action_cb == NULL) {
        return;
    }
    const intptr_t code = (intptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    const int index = (int)(code >> 2);
    const cyd_row_part_t part = (cyd_row_part_t)(code & 3);
    if (index < 0 || index >= s_view.row_count) {
        return;
    }
    s_action_cb(&s_view.rows[index], part, true);
}

static void banner_event_cb(lv_event_t *event) {
    const uint32_t id = (uint32_t)(uintptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    if (id != 0) {
        cyd_alerts_dismiss(id, true);
    }
}

static void option_event_cb(lv_event_t *event) {
    const intptr_t index = (intptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    cyd_prompt_t prompt;
    if (!cyd_prompt_snapshot(&prompt) || index < 0 || index >= prompt.option_count) {
        return;
    }
    cyd_prompt_answer(prompt.id, prompt.options[index].id);
}

static void cancel_event_cb(lv_event_t *event) {
    (void)event;
    cyd_prompt_t prompt;
    if (cyd_prompt_snapshot(&prompt)) {
        cyd_prompt_cancel(prompt.id, true);
    }
}

static void call_event_cb(lv_event_t *event) {
    (void)event;
    cyd_events_add("call", "user_call", "");
}

// Scene button: packed as (row_index << 8) | item_index so it cannot collide with row_event_cb.
static void scene_event_cb(lv_event_t *event) {
    const intptr_t code = (intptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    const int index = (int)((code >> 8) & 0xff);
    const int item = (int)(code & 0xff);
    if (index < 0 || index >= s_view.row_count) {
        return;
    }
    const cyd_row_t *row = &s_view.rows[index];
    if (row->type != CYD_ROW_SCENE_BAR || item < 0 || item >= row->item_count) {
        return;
    }
    if (s_scene_cb != NULL) {
        s_scene_cb(row->scene_items[item].entity, true);
    }
}

// The bottom-right cluster (WiFi / HA / badge) opens the device status sheet.
static void status_modal_event_cb(lv_event_t *event) {
    (void)event;
    cyd_ui_open_status_modal();
    cyd_ui_sync(true);
}

static void status_modal_close_cb(lv_event_t *event) {
    (void)event;
    s_status_modal_open = false;
    cyd_ui_sync(true);
}

// Thermostat sheet callbacks.
static void thermo_cancel_cb(lv_event_t *event) {
    (void)event;
    s_thermo.active = false;
    cyd_ui_sync(true);
}

static void thermo_apply_cb(lv_event_t *event) {
    (void)event;
    s_thermo.active = false;
    if (s_climate_cb != NULL) {
        s_climate_cb(&s_thermo.row, s_thermo.target_m, true);
    } else {
        cyd_ui_sync(true);
    }
}

static void thermo_refresh_target(void) {
    if (s_thermo_target_label == NULL) {
        return;
    }
    char text[48];
    char temp[24];
    cyd_ui_format_milli(s_thermo.target_m, temp, sizeof(temp));
    snprintf(text, sizeof(text), "%s%s%s", temp, s_thermo.row.unit[0] != '\0' ? " " : "",
             s_thermo.row.unit);
    lv_label_set_text(s_thermo_target_label, text);
    const bool at_min = s_thermo.target_m <= s_thermo.row.min_m;
    const bool at_max = s_thermo.target_m >= s_thermo.row.max_m;
    if (s_thermo_minus != NULL) {
        if (at_min) {
            lv_obj_add_state(s_thermo_minus, LV_STATE_DISABLED);
        } else {
            lv_obj_clear_state(s_thermo_minus, LV_STATE_DISABLED);
        }
    }
    if (s_thermo_plus != NULL) {
        if (at_max) {
            lv_obj_add_state(s_thermo_plus, LV_STATE_DISABLED);
        } else {
            lv_obj_clear_state(s_thermo_plus, LV_STATE_DISABLED);
        }
    }
}

static void thermo_step_cb(lv_event_t *event) {
    const intptr_t dir = (intptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    s_thermo.target_m = cyd_ui_step_milli(s_thermo.target_m, (int)dir, s_thermo.row.min_m,
                                          s_thermo.row.max_m, s_thermo.row.step_m);
    thermo_refresh_target();
}

// Entity sheet callbacks. Dispatch stays local: the action layer owns the optimistic model write and
// the queued HA call, so the LVGL task never waits on the network (I16).
static void entity_dispatch(int index) {
    if (!s_entity.active || index < 0 || index >= s_entity.action_count) {
        return;
    }
    s_entity.active = false;
    if (s_entity_cb != NULL) {
        s_entity_cb(&s_entity.row, index, true);
    } else {
        cyd_ui_sync(true);
    }
}

static void entity_action_cb(lv_event_t *event) {
    const intptr_t index = (intptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    entity_dispatch((int)index);
}

static void entity_close_cb(lv_event_t *event) {
    (void)event;
    s_entity.active = false;
    cyd_ui_sync(true);
}

static void message_close_cb(lv_event_t *event) {
    (void)event;
    s_message.active = false;
    cyd_ui_sync(true);
}

// Timer sheet callbacks: dispatch is local and the action layer owns the model write + event.
static void timer_dispatch(int op) {
    if (!s_timer.active) {
        return;
    }
    if (s_timer_cb != NULL) {
        s_timer_cb(&s_timer.row, op, true);
    } else {
        cyd_ui_sync(true);
    }
}

static void timer_action_cb(lv_event_t *event) {
    const intptr_t op = (intptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    timer_dispatch((int)op);
}

static void timer_close_cb(lv_event_t *event) {
    (void)event;
    s_timer.active = false;
    cyd_ui_sync(true);
}

static void entity_refresh_value(void);

static void entity_step(int direction) {
    if (!s_entity.active) {
        return;
    }
    const int index = direction > 0 ? 1 : 0;  // cyd_entity_actions: STEP_DOWN then STEP_UP
    if (index >= s_entity.action_count) {
        return;
    }
    const int32_t next = cyd_entity_step_milli(&s_entity.row, direction, s_entity.value_m);
    if (next == s_entity.value_m) {
        return;
    }
    s_entity.value_m = next;
    s_entity.row.value_m = next;  // the action layer reads the target from the row it is handed
    if (s_entity_cb != NULL) {
        s_entity_cb(&s_entity.row, index, true);
    }
    entity_refresh_value();
    cyd_ui_sync(true);
}

static void entity_step_cb(lv_event_t *event) {
    const intptr_t dir = (intptr_t)lv_obj_get_user_data(lv_event_get_target(event));
    entity_step((int)dir);
}

// --- rows ---------------------------------------------------------------------------------------
static void set_row_text(lv_obj_t *label, const char *text, bool animate) {
    if (label == NULL) {
        return;
    }
    const char *current = lv_label_get_text(label);
    if (current != NULL && strcmp(current, text) == 0) {
        return;
    }
    lv_label_set_text(label, text);
    if (animate) {
        fade_in(label, MOTION(MS_FADE));
    }
}

static void build_empty_state(lv_obj_t *parent, int y, int height) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    lv_obj_t *empty = make_obj(parent);
    lv_obj_set_pos(empty, t->outer_pad, y);
    lv_obj_set_size(empty, BOARD_LCD_H_RES - 2 * t->outer_pad, height);
    lv_obj_set_flex_flow(empty, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(empty, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(empty, 6, 0);
    lv_obj_set_style_bg_opa(empty, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(empty, LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t *icon = make_label(empty, LV_SYMBOL_LIST, &s_st_muted);
    lv_obj_set_style_text_font(icon, &lv_font_montserrat_28, 0);
    lv_obj_t *title = make_label(empty, "No screen set", &s_st_value);
    lv_obj_t *hint = make_label(empty, "Send a screen with screen_set", &s_st_muted);
    (void)title;
    (void)hint;
}

static void build_status_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    lv_obj_t *group = make_group(panel);
    lv_obj_set_flex_grow(group, 1);
    lv_obj_set_height(group, LV_PCT(100));

    lv_obj_t *dot = make_obj(group);
    lv_obj_set_size(dot, STATUS_DOT, STATUS_DOT);
    lv_obj_set_style_radius(dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(dot, lv_color_hex(tone_color(row->tone)), 0);
    lv_obj_set_style_bg_opa(dot, LV_OPA_COVER, 0);
    lv_obj_clear_flag(dot, LV_OBJ_FLAG_CLICKABLE);
    s_row_dot[index] = dot;

    lv_obj_t *label = make_label(group, row->label, &s_st_label);
    lv_obj_set_flex_grow(label, 1);
    lv_obj_set_height(label, 18);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    s_row_label[index] = label;

    lv_obj_t *value = make_label(panel, "", &s_st_value);
    lv_obj_set_width(value, 140);
    lv_obj_set_height(value, t->value_font_px >= 28 ? 34 : 26);
    lv_label_set_long_mode(value, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    s_row_value[index] = value;
}

static void build_action_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    lv_obj_t *label = make_label(panel, row->label, &s_st_label);
    lv_obj_set_flex_grow(label, 1);
    lv_obj_set_height(label, 18);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    s_row_label[index] = label;

    lv_obj_t *arrow = make_label(panel, LV_SYMBOL_RIGHT, &s_st_accent);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_20, 0);
}

static void build_toggle_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    lv_obj_t *label = make_label(panel, row->label, &s_st_label);
    lv_obj_set_flex_grow(label, 1);
    lv_obj_set_height(label, 18);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    s_row_label[index] = label;

    lv_obj_t *pill = make_obj(panel);
    lv_obj_set_size(pill, t->pill_width, t->pill_height);
    lv_obj_add_style(pill, &s_st_pill, 0);
    lv_obj_add_style(pill, &s_st_pill_on, LV_STATE_CHECKED);
    lv_obj_clear_flag(pill, LV_OBJ_FLAG_CLICKABLE);
    s_row_pill[index] = pill;

    lv_obj_t *knob = make_obj(pill);
    lv_obj_set_size(knob, t->knob_size, t->knob_size);
    lv_obj_add_style(knob, &s_st_knob, 0);
    lv_obj_add_style(knob, &s_st_knob_on, LV_STATE_CHECKED);
    lv_obj_align(knob, LV_ALIGN_LEFT_MID, 3, 0);
    s_row_knob[index] = knob;

    lv_obj_t *text = make_label(pill, row->on ? "ON" : "OFF", &s_st_muted);
    lv_obj_align(text, LV_ALIGN_LEFT_MID, row->on ? 7 : (t->pill_width - 28), 0);
    s_row_knob_text[index] = text;
}

static void build_stepper_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    const int value_width = s_theme == CYD_THEME_CONTRAST ? 92 : 60;
    lv_obj_t *label = make_label(panel, row->label, &s_st_label);
    lv_obj_set_flex_grow(label, 1);
    lv_obj_set_height(label, 18);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    s_row_label[index] = label;

    lv_obj_t *group = make_group(panel);
    lv_obj_set_style_pad_column(group, 4, 0);
    lv_obj_set_width(group, t->stepper_button * 2 + value_width + 8);

    lv_obj_t *minus = make_obj(group);
    lv_obj_set_size(minus, t->stepper_button, t->stepper_button);
    lv_obj_add_style(minus, &s_st_button, 0);
    lv_obj_add_style(minus, &s_st_button_pressed, LV_STATE_PRESSED);
    lv_obj_add_flag(minus, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(minus, (void *)(intptr_t)((index << 2) | CYD_PART_MINUS));
    lv_obj_add_event_cb(minus, row_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *minus_label = make_label(minus, LV_SYMBOL_MINUS, &s_st_label);
    lv_obj_center(minus_label);

    lv_obj_t *value = make_label(group, "", &s_st_value);
    lv_obj_set_width(value, value_width);
    lv_obj_set_height(value, t->value_font_px >= 28 ? 34 : 26);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(value, LV_LABEL_LONG_DOT);
    s_row_value[index] = value;

    lv_obj_t *plus = make_obj(group);
    lv_obj_set_size(plus, t->stepper_button, t->stepper_button);
    lv_obj_add_style(plus, &s_st_button, 0);
    lv_obj_add_style(plus, &s_st_button_pressed, LV_STATE_PRESSED);
    lv_obj_add_flag(plus, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(plus, (void *)(intptr_t)((index << 2) | CYD_PART_PLUS));
    lv_obj_add_event_cb(plus, row_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *plus_label = make_label(plus, LV_SYMBOL_PLUS, &s_st_label);
    lv_obj_center(plus_label);
}

static void build_climate_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    // Leading dot + label, matching the status row's geometry. The dot is ACCENT, not tone: the
    // status dot reports availability (green = ok), but a green dot on a climate card would falsely
    // read as "online"; accent is the same colour as this row's target value and arrow, marking it as
    // the climate category / interactive target. LVGL's stock symbol set has no thermometer (TINT is
    // a water droplet, CHARGE a bolt), so the ball is the honest fallback rather than a wrong glyph.
    build_title_group(panel, index, row->label, t->accent);

    lv_obj_t *group = make_group(panel);
    lv_obj_set_style_pad_column(group, 6, 0);

    lv_obj_t *current = make_label(group, "", &s_st_muted_small);
    lv_obj_set_style_text_color(current, lv_color_hex(t->text_muted), 0);
    s_climate_cur[index] = current;

    lv_obj_t *target = make_label(group, "", &s_st_value);
    lv_obj_set_style_text_color(target, lv_color_hex(t->accent), 0);
    lv_obj_set_height(target, t->value_font_px >= 28 ? 34 : 26);
    s_climate_target[index] = target;

    lv_obj_t *arrow = make_label(panel, LV_SYMBOL_RIGHT, &s_st_accent);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_20, 0);
}

static void build_multi_status_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(panel, 0, 0);
    const lv_font_t *value_font =
        t->value_font_px >= 28 ? &lv_font_montserrat_20 : &lv_font_montserrat_14;
    for (int i = 0; i < row->item_count && i < CYD_MULTI_ITEMS_MAX; i++) {
        if (i > 0) {
            lv_obj_t *divider = make_obj(panel);
            lv_obj_set_width(divider, 1);
            lv_obj_set_height(divider, LV_PCT(62));
            lv_obj_add_style(divider, &s_st_divider, 0);
            lv_obj_clear_flag(divider, LV_OBJ_FLAG_CLICKABLE);
        }
        lv_obj_t *segment = make_obj(panel);
        lv_obj_set_flex_grow(segment, 1);
        lv_obj_set_height(segment, LV_PCT(100));
        lv_obj_set_flex_flow(segment, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(segment, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_all(segment, 0, 0);
        lv_obj_set_style_bg_opa(segment, LV_OPA_TRANSP, 0);

        lv_obj_t *cell_label = make_label(segment, row->multi_items[i].label, &s_st_muted_small);
        lv_obj_set_width(cell_label, LV_PCT(100));
        lv_obj_set_style_text_align(cell_label, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(cell_label, LV_LABEL_LONG_DOT);
        s_multi_label[index][i] = cell_label;

        lv_obj_t *cell_value = make_label(segment, "", &s_st_small);
        lv_obj_set_style_text_font(cell_value, value_font, 0);
        lv_obj_set_width(cell_value, LV_PCT(100));
        lv_obj_set_style_text_align(cell_value, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(cell_value, LV_LABEL_LONG_DOT);
        s_multi_value[index][i] = cell_value;
    }
}

static void build_scene_bar_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(panel, 4, 0);
    const int count = row->item_count > 0 ? row->item_count : 1;
    for (int i = 0; i < row->item_count && i < CYD_SCENE_ITEMS_MAX; i++) {
        lv_obj_t *button = make_obj(panel);
        lv_obj_set_flex_grow(button, 1);
        lv_obj_set_height(button, t->row_height - 6);
        lv_obj_add_style(button, &s_st_button, 0);
        lv_obj_add_style(button, &s_st_button_pressed, LV_STATE_PRESSED);
        lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(button, (void *)(intptr_t)((index << 8) | i));
        lv_obj_add_event_cb(button, scene_event_cb, LV_EVENT_CLICKED, NULL);

        lv_obj_t *label = make_label(button, row->scene_items[i].label, &s_st_small);
        lv_obj_set_width(label, LV_PCT(90));
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        lv_obj_center(label);
    }
    (void)count;
}

static void build_message_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    lv_obj_set_flex_align(panel, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(panel, 8, 0);

    lv_obj_t *sender = make_label(panel, row->message.sender, &s_st_accent_small);
    lv_obj_set_style_max_width(sender, 96, 0);
    lv_label_set_long_mode(sender, LV_LABEL_LONG_DOT);
    s_msg_sender[index] = sender;

    const lv_font_t *text_font = &lv_font_montserrat_12;
    const int line_h = lv_font_get_line_height(text_font);
    lv_obj_t *text = make_label(panel, "", &s_st_small);
    lv_obj_set_flex_grow(text, 1);
    lv_obj_set_height(text, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(text, line_h * 2, 0);
    lv_obj_set_style_text_font(text, text_font, 0);
    lv_obj_set_style_text_color(text, lv_color_hex(cyd_ui_tokens(s_theme)->text), 0);
    lv_label_set_long_mode(text, LV_LABEL_LONG_DOT);
    s_msg_text[index] = text;

    // Tappable affordance: the whole row opens the full-content detail sheet.
    lv_obj_t *arrow = make_label(panel, LV_SYMBOL_RIGHT, &s_st_accent);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_20, 0);
}

// Generic HA entity row: label, the live state (poller-fed) and an arrow that opens the sheet.
static void build_entity_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    lv_obj_t *label = make_label(panel, row->label, &s_st_label);
    lv_obj_set_flex_grow(label, 1);
    lv_obj_set_height(label, 18);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    s_row_label[index] = label;

    lv_obj_t *value = make_label(panel, "", &s_st_value);
    lv_obj_set_width(value, 120);
    lv_obj_set_height(value, t->value_font_px >= 28 ? 34 : 26);
    lv_label_set_long_mode(value, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    s_row_value[index] = value;

    lv_obj_t *arrow = make_label(panel, LV_SYMBOL_RIGHT, &s_st_accent);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_20, 0);
    lv_obj_set_style_margin_left(arrow, 6, 0);
}

// Countdown timer row: label, the remaining time (updated once a second) and an arrow to the sheet.
static void build_timer_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    lv_obj_t *label = make_label(panel, row->label, &s_st_label);
    lv_obj_set_flex_grow(label, 1);
    lv_obj_set_height(label, 18);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    s_row_label[index] = label;

    lv_obj_t *value = make_label(panel, "", &s_st_value);
    lv_obj_set_width(value, 120);
    lv_obj_set_height(value, t->value_font_px >= 28 ? 34 : 26);
    lv_label_set_long_mode(value, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    s_row_value[index] = value;

    lv_obj_t *arrow = make_label(panel, LV_SYMBOL_RIGHT, &s_st_accent);
    lv_obj_set_style_text_font(arrow, &lv_font_montserrat_20, 0);
    lv_obj_set_style_margin_left(arrow, 6, 0);
}

// Clock row: optional label + date line on the left, the big local HH:MM on the right. Repainted
// once a second by countdown_tick_cb from the wall clock (no model change, no rev bump).
static void build_clock_row(lv_obj_t *panel, int index, const cyd_row_t *row) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    lv_obj_t *group = make_obj(panel);
    lv_obj_set_flex_grow(group, 1);
    lv_obj_set_height(group, LV_PCT(100));
    lv_obj_set_flex_flow(group, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(group, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(group, 0, 0);
    lv_obj_set_style_pad_row(group, 0, 0);
    lv_obj_set_style_bg_opa(group, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(group, LV_OBJ_FLAG_CLICKABLE);
    if (row->label[0] != '\0') {
        lv_obj_t *label = make_label(group, row->label, &s_st_label);
        lv_obj_set_style_max_width(label, 160, 0);
        lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
        s_row_label[index] = label;
    }
    s_clock_date[index] = make_label(group, "", &s_st_muted_small);

    lv_obj_t *value = make_label(panel, "", &s_st_value);
    lv_obj_set_width(value, 140);
    lv_obj_set_height(value, t->value_font_px >= 28 ? 34 : 26);
    lv_label_set_long_mode(value, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
    s_row_value[index] = value;
}

static void build_row(lv_obj_t *parent, int index) {
    const cyd_row_t *row = &s_view.rows[index];
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    s_row_label[index] = NULL;
    s_row_value[index] = NULL;
    s_row_dot[index] = NULL;
    s_row_pill[index] = NULL;
    s_row_knob[index] = NULL;
    s_row_knob_text[index] = NULL;
    s_climate_cur[index] = NULL;
    s_climate_target[index] = NULL;
    s_msg_sender[index] = NULL;
    s_msg_text[index] = NULL;
    s_clock_date[index] = NULL;
    for (int i = 0; i < CYD_MULTI_ITEMS_MAX; i++) {
        s_multi_label[index][i] = NULL;
        s_multi_value[index][i] = NULL;
    }
    if (row->type == CYD_ROW_DIVIDER) {
        lv_obj_t *line = make_obj(parent);
        lv_obj_set_width(line, LV_PCT(100));
        lv_obj_set_height(line, 1);
        lv_obj_add_style(line, &s_st_divider, 0);
        lv_obj_clear_flag(line, LV_OBJ_FLAG_CLICKABLE);
        return;
    }

    lv_obj_t *panel = make_obj(parent);
    lv_obj_set_width(panel, LV_PCT(100));
    lv_obj_set_height(panel, t->row_height);
    lv_obj_add_style(panel, &s_st_card, 0);
    lv_obj_add_style(panel, &s_st_card_pressed, LV_STATE_PRESSED);
    make_row_flex(panel);

    const bool row_clickable = row->type == CYD_ROW_STATUS || row->type == CYD_ROW_ACTION ||
                               row->type == CYD_ROW_TOGGLE || row->type == CYD_ROW_CLIMATE ||
                               row->type == CYD_ROW_ENTITY || row->type == CYD_ROW_MESSAGE ||
                               row->type == CYD_ROW_TIMER;
    if (row_clickable) {
        lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(panel, (void *)(intptr_t)(index << 2));
        lv_obj_add_event_cb(panel, row_event_cb, LV_EVENT_CLICKED, NULL);
    }

    switch (row->type) {
        case CYD_ROW_STATUS:
            build_status_row(panel, index, row);
            break;
        case CYD_ROW_ACTION:
            build_action_row(panel, index, row);
            break;
        case CYD_ROW_TOGGLE:
            build_toggle_row(panel, index, row);
            break;
        case CYD_ROW_STEPPER:
            build_stepper_row(panel, index, row);
            break;
        case CYD_ROW_CLIMATE:
            build_climate_row(panel, index, row);
            break;
        case CYD_ROW_MULTI_STATUS:
            build_multi_status_row(panel, index, row);
            break;
        case CYD_ROW_SCENE_BAR:
            build_scene_bar_row(panel, index, row);
            break;
        case CYD_ROW_MESSAGE:
            build_message_row(panel, index, row);
            break;
        case CYD_ROW_ENTITY:
            build_entity_row(panel, index, row);
            break;
        case CYD_ROW_TIMER:
            build_timer_row(panel, index, row);
            break;
        case CYD_ROW_CLOCK:
            build_clock_row(panel, index, row);
            break;
        case CYD_ROW_DIVIDER:
        default:
            break;
    }
}

static void update_row_values(bool animate) {
    for (int i = 0; i < s_view.row_count; i++) {
        const cyd_row_t *row = &s_view.rows[i];
        if (s_row_label[i] != NULL) {
            set_row_text(s_row_label[i], row->label, false);
        }
        switch (row->type) {
            case CYD_ROW_STATUS: {
                char text[48];
                if (row->value[0] == '\0' || (row->entity[0] != '\0' && strcmp(row->value, "-") == 0)) {
                    snprintf(text, sizeof(text), "%s", row->entity[0] != '\0' ? "-" : "");
                } else if (row->unit[0] != '\0') {
                    snprintf(text, sizeof(text), "%s %s", row->value, row->unit);
                } else {
                    snprintf(text, sizeof(text), "%s", row->value);
                }
                set_row_text(s_row_value[i], text, animate);
                if (s_row_value[i] != NULL) {
                    lv_obj_set_style_text_color(s_row_value[i], lv_color_hex(tone_color(row->tone)), 0);
                }
                if (s_row_dot[i] != NULL) {
                    lv_obj_set_style_bg_color(s_row_dot[i],
                                              lv_color_hex(row->tone == CYD_TONE_DEFAULT
                                                               ? cyd_ui_tokens(s_theme)->muted
                                                               : tone_color(row->tone)),
                                              0);
                }
                break;
            }
            case CYD_ROW_TOGGLE: {
                const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
                lv_obj_t *pill = s_row_pill[i];
                lv_obj_t *knob = s_row_knob[i];
                if (pill != NULL) {
                    if (row->on) {
                        lv_obj_add_state(pill, LV_STATE_CHECKED);
                    } else {
                        lv_obj_clear_state(pill, LV_STATE_CHECKED);
                    }
                }
                if (knob != NULL) {
                    if (row->on) {
                        lv_obj_add_state(knob, LV_STATE_CHECKED);
                    } else {
                        lv_obj_clear_state(knob, LV_STATE_CHECKED);
                    }
                }
                if (s_row_knob_text[i] != NULL) {
                    lv_label_set_text(s_row_knob_text[i], row->on ? "ON" : "OFF");
                    lv_obj_set_style_text_color(
                        s_row_knob_text[i],
                        lv_color_hex(row->on ? t->on_accent : t->text_muted), 0);
                    lv_obj_align(s_row_knob_text[i], LV_ALIGN_LEFT_MID,
                                 row->on ? 7 : (t->pill_width - 28), 0);
                }
                break;
            }
            case CYD_ROW_STEPPER: {
                char text[48];
                format_milli(row->value_m, text, sizeof(text));
                char with_unit[96];
                if (row->unit[0] != '\0') {
                    snprintf(with_unit, sizeof(with_unit), "%s %s", text, row->unit);
                } else {
                    snprintf(with_unit, sizeof(with_unit), "%s", text);
                }
                set_row_text(s_row_value[i], with_unit, animate);
                break;
            }
            case CYD_ROW_CLIMATE: {
                char current[40];
                char target[40];
                char num[24];
                if (row->climate.current_unit[0] != '\0') {
                    format_milli(row->climate.current_value_m, num, sizeof(num));
                    snprintf(current, sizeof(current), "%s %s", num, row->climate.current_unit);
                } else {
                    format_milli(row->climate.current_value_m, current, sizeof(current));
                }
                format_milli(row->climate.target_value_m, num, sizeof(num));
                snprintf(target, sizeof(target), "%s%s%s", num, row->unit[0] != '\0' ? " " : "",
                         row->unit);
                set_row_text(s_climate_cur[i], current, false);
                set_row_text(s_climate_target[i], target, animate);
                break;
            }
            case CYD_ROW_MULTI_STATUS: {
                const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
                for (int item = 0; item < row->item_count && item < CYD_MULTI_ITEMS_MAX; item++) {
                    char text[48];
                    const cyd_multi_item_t *cell = &row->multi_items[item];
                    if (cell->unit[0] != '\0') {
                        snprintf(text, sizeof(text), "%s %s", cell->value, cell->unit);
                    } else {
                        snprintf(text, sizeof(text), "%s", cell->value);
                    }
                    set_row_text(s_multi_value[i][item], text, animate);
                    if (s_multi_value[i][item] != NULL) {
                        lv_obj_set_style_text_color(
                            s_multi_value[i][item],
                            lv_color_hex(cell->tone == CYD_TONE_DEFAULT ? t->text
                                                                       : tone_color(cell->tone)),
                            0);
                    }
                }
                break;
            }
            case CYD_ROW_MESSAGE: {
                // row_update patches `value` in place; the canonical document keeps `text`. Show the
                // patched text when present so a note can change without a rebuild or height change.
                const char *text =
                    row->value[0] != '\0' ? row->value : row->message.text;
                set_row_text(s_msg_text[i], text, false);
                break;
            }
            case CYD_ROW_ENTITY: {
                const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
                char text[48];
                cyd_entity_state_text(row->entity, row->value, text, sizeof(text));
                set_row_text(s_row_value[i], text, animate);
                if (s_row_value[i] != NULL) {
                    lv_obj_set_style_text_color(
                        s_row_value[i],
                        lv_color_hex(row->tone == CYD_TONE_DEFAULT ? t->text : tone_color(row->tone)),
                        0);
                }
                break;
            }
            case CYD_ROW_TIMER: {
                const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
                char text[24];
                timer_value_text(row, text, sizeof(text));
                set_row_text(s_row_value[i], text, false);
                if (s_row_value[i] != NULL) {
                    uint32_t color = t->text;
                    if (row->timer.state == CYD_TIMER_RUNNING) {
                        color = t->accent;
                    } else if (row->timer.state == CYD_TIMER_DONE) {
                        color = t->ok;
                    } else if (row->timer.state == CYD_TIMER_PAUSED) {
                        color = t->text_muted;
                    }
                    lv_obj_set_style_text_color(s_row_value[i], lv_color_hex(color), 0);
                }
                break;
            }
            case CYD_ROW_CLOCK: {
                char time_text[16];
                char date_text[24];
                clock_row_text(row, time_text, sizeof(time_text), date_text, sizeof(date_text));
                set_row_text(s_row_value[i], time_text, false);
                set_row_text(s_clock_date[i], date_text, false);
                break;
            }
            case CYD_ROW_SCENE_BAR:
            default:
                break;
        }
    }
}

// --- screen -------------------------------------------------------------------------------------
static void build_status_strip(void) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    s_strip = make_obj(s_screen);
    lv_obj_add_style(s_strip, &s_st_strip, 0);
    lv_obj_set_pos(s_strip, 0, BOARD_LCD_V_RES - t->strip_height);
    lv_obj_set_size(s_strip, BOARD_LCD_H_RES, t->strip_height);
    lv_obj_set_flex_flow(s_strip, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s_strip, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_left(s_strip, 8, 0);
    lv_obj_set_style_pad_right(s_strip, 8, 0);
    lv_obj_clear_flag(s_strip, LV_OBJ_FLAG_SCROLLABLE);

    s_strip_left = make_group(s_strip);
    lv_obj_set_flex_grow(s_strip_left, 1);
    lv_obj_set_height(s_strip_left, LV_PCT(100));

    s_strip_dot = make_obj(s_strip_left);
    lv_obj_set_size(s_strip_dot, 6, 6);
    lv_obj_set_style_radius(s_strip_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_strip_dot, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_strip_dot, LV_OBJ_FLAG_CLICKABLE);

    // Date-time between the connection dot and the screen name: "dd-mmm-yy hh:mm am/pm". Empty
    // while the clock is unsynced, so the boot render shows nothing rather than a guessed time.
    s_strip_clock = make_label(s_strip_left, "", &s_st_muted_small);
    lv_obj_set_height(s_strip_clock, 18);
    lv_label_set_long_mode(s_strip_clock, LV_LABEL_LONG_DOT);

    s_strip_title = make_label(s_strip_left, "", &s_st_muted);
    lv_obj_set_flex_grow(s_strip_title, 1);
    lv_obj_set_height(s_strip_title, 18);
    lv_label_set_long_mode(s_strip_title, LV_LABEL_LONG_DOT);

    s_strip_offline = make_label(s_strip_left, "offline", &s_st_muted);
    lv_obj_set_width(s_strip_offline, 50);
    lv_obj_set_height(s_strip_offline, 18);
    lv_label_set_long_mode(s_strip_offline, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_color(s_strip_offline, lv_color_hex(t->err), 0);

    lv_obj_t *right = make_group(s_strip);
    // Content-sized so the left group (dot + date-time + screen name) gets the remaining width;
    // presence and the alert badge widen the cluster only while they are shown.
    lv_obj_set_width(right, LV_SIZE_CONTENT);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 4, 0);
    lv_obj_set_height(right, LV_PCT(100));
    // The whole WiFi/HA/badge cluster is the status-sheet target; the call glyph keeps its own tap.
    lv_obj_add_flag(right, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(right, status_modal_event_cb, LV_EVENT_CLICKED, NULL);

    s_strip_spinner = lv_spinner_create(right);
    lv_obj_set_size(s_strip_spinner, 12, 12);
    lv_spinner_set_anim_params(s_strip_spinner, 1000, 60);
    lv_obj_add_flag(s_strip_spinner, LV_OBJ_FLAG_HIDDEN);

    s_strip_presence = make_label(right, "", &s_st_accent);
    lv_obj_set_width(s_strip_presence, 40);
    lv_obj_set_height(s_strip_presence, 18);
    lv_label_set_long_mode(s_strip_presence, LV_LABEL_LONG_DOT);
    lv_obj_add_flag(s_strip_presence, LV_OBJ_FLAG_HIDDEN);

    s_strip_badge = make_group(right);
    lv_obj_set_size(s_strip_badge, 34, 18);
    lv_obj_set_style_pad_column(s_strip_badge, 2, 0);
    lv_obj_add_flag(s_strip_badge, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *bell = make_label(s_strip_badge, LV_SYMBOL_BELL, &s_st_accent);
    lv_obj_set_style_text_color(bell, lv_color_hex(t->warn), 0);
    s_strip_badge_count = make_label(s_strip_badge, "", &s_st_muted);
    lv_obj_set_style_text_color(s_strip_badge_count, lv_color_hex(t->warn), 0);

    s_strip_wifi = make_label(right, LV_SYMBOL_WIFI, &s_st_muted);
    s_strip_ha = make_label(right, LV_SYMBOL_HOME, &s_st_muted);
    lv_obj_t *call = make_label(right, LV_SYMBOL_CALL, &s_st_accent);
    lv_obj_add_flag(call, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(call, call_event_cb, LV_EVENT_CLICKED, NULL);
}

static void build_screen(void) {
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    lv_obj_t *old = s_screen;
    s_screen = lv_obj_create(NULL);
    lv_obj_add_style(s_screen, &s_st_screen, 0);
    lv_obj_clear_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    int rows_top = t->outer_pad;
    if (CYD_UI_TITLE_BAR) {
        lv_obj_t *title = make_label(s_screen,
                                     s_view.title[0] != '\0' ? s_view.title : "cyd4agents",
                                     &s_st_value);
        lv_obj_set_pos(title, 10, 4);
        lv_obj_t *rule = make_obj(s_screen);
        lv_obj_set_pos(rule, 0, TITLE_H - 2);
        lv_obj_set_size(rule, BOARD_LCD_H_RES, 2);
        lv_obj_set_style_bg_color(rule, lv_color_hex(t->accent), 0);
        lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
        lv_obj_clear_flag(rule, LV_OBJ_FLAG_CLICKABLE);
        rows_top = TITLE_H + 4;
    }

    const int rows_height = BOARD_LCD_V_RES - rows_top - t->strip_height - 4;
    const int count = s_view.row_count;
    s_rows = NULL;
    if (count == 0) {
        build_empty_state(s_screen, rows_top, rows_height);
    } else {
        s_rows = make_obj(s_screen);
        lv_obj_set_pos(s_rows, t->outer_pad, rows_top);
        lv_obj_set_size(s_rows, BOARD_LCD_H_RES - 2 * t->outer_pad, rows_height);
        lv_obj_set_flex_flow(s_rows, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(s_rows, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                              LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_all(s_rows, 0, 0);
        lv_obj_set_style_pad_row(s_rows, t->row_gap, 0);
        lv_obj_set_style_pad_right(s_rows, 4, 0);
        lv_obj_set_scroll_dir(s_rows, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(s_rows, count > 5 ? LV_SCROLLBAR_MODE_ON
                                                    : LV_SCROLLBAR_MODE_OFF);
        lv_obj_set_style_bg_opa(s_rows, LV_OPA_TRANSP, 0);
        lv_obj_add_style(s_rows, &s_st_scrollbar, LV_PART_SCROLLBAR | LV_STATE_DEFAULT);
        if (count > 5) {
            lv_obj_add_flag(s_rows, LV_OBJ_FLAG_SCROLLABLE);
        } else {
            lv_obj_clear_flag(s_rows, LV_OBJ_FLAG_SCROLLABLE);
        }
        for (int i = 0; i < count; i++) {
            build_row(s_rows, i);
        }
    }

    // The strip pointers are about to be reassigned by build_status_strip(); clear them first so a
    // partially built screen never keeps a pointer into the one being deleted.
    s_strip_clock = NULL;
    build_status_strip();

    s_banner = NULL;
    s_modal = NULL;
    s_banner_sig[0] = '\0';
    s_modal_sig[0] = '\0';
    // The old screen was deleted, so the sheets/toast that were its children are gone too.
    s_status_modal = NULL;
    s_status_modal_open = false;
    s_status_modal_sig = 0;
    s_status_fw_value = NULL;
    s_status_uptime_value = NULL;
    s_status_heap_value = NULL;
    s_thermo_modal = NULL;
    s_thermo.active = false;
    s_entity_modal = NULL;
    s_entity.active = false;
    s_entity_value_label = NULL;
    s_entity_minus = NULL;
    s_entity_plus = NULL;
    s_message_modal = NULL;
    s_message.active = false;
    s_timer_modal = NULL;
    s_timer_title_label = NULL;
    s_timer_value_label = NULL;
    s_timer_state_label = NULL;
    s_timer.active = false;
    s_toast = NULL;
    s_toast_text[0] = '\0';

    lv_screen_load(s_screen);
    if (old != NULL) {
        lv_obj_delete_async(old);
    }
    update_row_values(false);
}

static void update_strip(void) {
    if (s_strip == NULL) {
        return;
    }
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    if (s_strip_title != NULL) {
        set_row_text(s_strip_title, s_view.title[0] != '\0' ? s_view.title : "cyd4agents", false);
    }
    if (s_strip_clock != NULL) {
        char datetime[32];
        footer_datetime_text(datetime, sizeof(datetime));
        set_row_text(s_strip_clock, datetime, false);
    }
    if (s_strip_dot != NULL) {
        lv_obj_set_style_bg_color(s_strip_dot,
                                  lv_color_hex(s_status.wifi ? t->ok : t->err), 0);
    }
    if (s_strip_offline != NULL) {
        if (s_status.wifi) {
            lv_obj_add_flag(s_strip_offline, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_clear_flag(s_strip_offline, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_strip_wifi != NULL) {
        lv_obj_set_style_text_color(s_strip_wifi,
                                    lv_color_hex(s_status.wifi ? t->ok : t->muted), 0);
    }
    if (s_strip_ha != NULL) {
        lv_obj_set_style_text_color(s_strip_ha,
                                    lv_color_hex(s_status.ha ? t->ok : t->muted), 0);
    }

    char presence[80];
    const bool have_presence = cyd_presence_text(presence, sizeof(presence));
    if (s_strip_spinner != NULL) {
        if (have_presence) {
            lv_obj_clear_flag(s_strip_spinner, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_strip_spinner, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (s_strip_presence != NULL) {
        if (have_presence) {
            set_row_text(s_strip_presence, presence, false);
            lv_obj_clear_flag(s_strip_presence, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_strip_presence, LV_OBJ_FLAG_HIDDEN);
        }
    }

    cyd_alert_t alerts[CYD_ALERTS_MAX];
    const int alert_count = cyd_alerts_active(alerts, CYD_ALERTS_MAX);
    if (s_strip_badge != NULL) {
        if (alert_count > 0) {
            bool urgent = false;
            for (int i = 0; i < alert_count; i++) {
                if (alerts[i].tone == CYD_TONE_ERR) {
                    urgent = true;
                }
            }
            char text[8];
            snprintf(text, sizeof(text), "%d", alert_count);
            lv_label_set_text(s_strip_badge_count, text);
            const uint32_t color = urgent ? t->err : t->warn;
            lv_obj_set_style_text_color(lv_obj_get_child(s_strip_badge, 0),
                                        lv_color_hex(color), 0);
            lv_obj_set_style_text_color(s_strip_badge_count, lv_color_hex(color), 0);
            lv_obj_clear_flag(s_strip_badge, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(s_strip_badge, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

// --- alert banner -------------------------------------------------------------------------------
static void build_banner(void) {
    cyd_alert_t alerts[CYD_ALERTS_MAX];
    const int active = cyd_alerts_active(alerts, CYD_ALERTS_MAX);
    const int count = active > 2 ? 2 : active;
    char sig[48];
    snprintf(sig, sizeof(sig), "%d:%lu:%lu", count,
             (unsigned long)(count > 0 ? alerts[0].id : 0),
             (unsigned long)(count > 1 ? alerts[1].id : 0));
    if (strcmp(sig, s_banner_sig) == 0) {
        return;
    }
    strncpy(s_banner_sig, sig, sizeof(s_banner_sig) - 1);
    if (s_banner != NULL) {
        lv_obj_delete_async(s_banner);
        s_banner = NULL;
    }
    if (count == 0) {
        return;
    }

    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    const int card_h = 38;
    const int gap = 4;
    const int height = count * card_h + (count - 1) * gap;
    s_banner = make_obj(s_screen);
    lv_obj_set_pos(s_banner, 4, -height);
    lv_obj_set_size(s_banner, BOARD_LCD_H_RES - 8, height);
    lv_obj_set_flex_flow(s_banner, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_banner, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(s_banner, 0, 0);
    lv_obj_set_style_pad_row(s_banner, gap, 0);
    lv_obj_set_style_bg_opa(s_banner, LV_OPA_TRANSP, 0);

    for (int i = 0; i < count; i++) {
        const cyd_alert_t *alert = &alerts[i];
        lv_obj_t *card = make_obj(s_banner);
        lv_obj_set_width(card, LV_PCT(100));
        lv_obj_set_height(card, card_h);
        lv_obj_add_style(card, &s_st_card, 0);
        lv_obj_add_style(card, &s_st_card_pressed, LV_STATE_PRESSED);
        lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(card, (void *)(uintptr_t)alert->id);
        lv_obj_add_event_cb(card, banner_event_cb, LV_EVENT_CLICKED, NULL);

        lv_obj_t *stripe = make_obj(card);
        lv_obj_set_pos(stripe, 0, 0);
        lv_obj_set_size(stripe, 3, card_h);
        lv_obj_set_style_bg_color(stripe, lv_color_hex(tone_color(alert->tone)), 0);
        lv_obj_set_style_bg_opa(stripe, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(stripe, 0, 0);
        lv_obj_clear_flag(stripe, LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t *title = make_label(card, alert->title, &s_st_label);
        lv_obj_set_pos(title, 10, 2);
        lv_obj_set_width(title, BOARD_LCD_H_RES - 32);
        lv_obj_set_height(title, 16);
        lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_font(title, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(title, lv_color_hex(t->text), 0);
        if (alert->body[0] != '\0') {
            lv_obj_t *body = make_label(card, alert->body, &s_st_muted);
            lv_obj_set_pos(body, 10, 19);
            lv_obj_set_width(body, BOARD_LCD_H_RES - 32);
            lv_obj_set_height(body, 16);
            lv_label_set_long_mode(body, LV_LABEL_LONG_DOT);
        }
    }
    animate_y(s_banner, -height, 0, MOTION(MS_BANNER));
}

// --- ask modal ----------------------------------------------------------------------------------
static void build_modal(void) {
    cyd_prompt_t prompt;
    const bool active = cyd_prompt_snapshot(&prompt);
    char sig[48];
    snprintf(sig, sizeof(sig), "%lu:%d", (unsigned long)(active ? prompt.id : 0),
             active ? (prompt.answered ? 2 : 1) : 0);
    if (strcmp(sig, s_modal_sig) == 0) {
        return;
    }
    strncpy(s_modal_sig, sig, sizeof(s_modal_sig) - 1);
    if (s_modal != NULL) {
        lv_obj_delete_async(s_modal);
        s_modal = NULL;
    }
    if (!active || prompt.answered || !prompt.active) {
        return;
    }

    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    s_modal = make_obj(s_screen);
    lv_obj_set_pos(s_modal, 0, 0);
    lv_obj_set_size(s_modal, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_bg_color(s_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_modal, LV_OPA_40, 0);
    lv_obj_add_flag(s_modal, LV_OBJ_FLAG_CLICKABLE); // swallow taps; backdrop never answers
    lv_obj_clear_flag(s_modal, LV_OBJ_FLAG_SCROLLABLE);

    // The card is clamped inside the panel and its content is one flex column. Nothing uses a fixed
    // Y offset, so a wrapped question pushes the buttons down instead of colliding with them.
    const int card_w = BOARD_LCD_H_RES - 20;
    const int card_h = BOARD_LCD_V_RES - 24;
    lv_obj_t *card = make_obj(s_modal);
    lv_obj_set_pos(card, 10, 12);
    lv_obj_set_size(card, card_w, card_h);
    lv_obj_add_style(card, &s_st_card, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(prompt.urgent ? t->err : t->border), 0);
    lv_obj_set_style_shadow_width(card, 16, 0);
    lv_obj_set_style_shadow_opa(card, LV_OPA_40, 0);
    lv_obj_set_style_shadow_color(card, lv_color_hex(0x000000), 0);
    lv_obj_set_style_shadow_offset_y(card, 4, 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_style_pad_row(card, 8, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    char who[CYD_AGENT_LEN + 8];
    snprintf(who, sizeof(who), "%s ASKS", prompt.agent[0] != '\0' ? prompt.agent : "AGENT");
    for (char *p = who; *p != '\0'; p++) {
        if (*p >= 'a' && *p <= 'z') {
            *p = (char)(*p - 'a' + 'A');
        }
    }
    lv_obj_t *agent = make_label(card, who, &s_st_accent);
    lv_obj_set_width(agent, LV_PCT(100));
    lv_obj_set_height(agent, lv_font_get_line_height(&lv_font_montserrat_14));
    lv_obj_set_style_text_font(agent, &lv_font_montserrat_14, 0);
    lv_obj_set_style_text_letter_space(agent, 1, 0);
    lv_label_set_long_mode(agent, LV_LABEL_LONG_DOT);

    // The question is three-quarters the 14 px agent name and spans the full card content width.
    // WRAP grows the label to its content; a two-line cap keeps the buttons on screen and DOTS adds
    // an ellipsis only when the text is clamped.
    const lv_font_t *question_font = &lv_font_montserrat_12;
    const int question_line_h = lv_font_get_line_height(question_font);
    lv_obj_t *question = make_label(card, prompt.question, &s_st_value);
    lv_obj_set_width(question, LV_PCT(100));
    lv_obj_set_height(question, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(question, question_line_h * 2, 0);
    lv_obj_set_style_text_font(question, question_font, 0);
    lv_obj_set_style_text_color(question, lv_color_hex(t->text), 0);
    lv_label_set_long_mode(question, LV_LABEL_LONG_DOT);

    // Options take the remaining height in the column and never shrink below the minimum tap target.
    lv_obj_t *options = make_obj(card);
    lv_obj_set_width(options, LV_PCT(100));
    lv_obj_set_flex_grow(options, 1);
    lv_obj_set_flex_flow(options, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(options, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(options, 0, 0);
    lv_obj_set_style_pad_row(options, 6, 0);
    lv_obj_set_style_bg_opa(options, LV_OPA_TRANSP, 0);
    lv_obj_set_scroll_dir(options, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(options, LV_SCROLLBAR_MODE_OFF);

    for (int i = 0; i < prompt.option_count; i++) {
        lv_obj_t *button = make_obj(options);
        lv_obj_set_width(button, LV_PCT(100));
        lv_obj_set_flex_grow(button, 1);
        lv_obj_set_style_min_height(button, t->min_target, 0);
        lv_obj_set_style_max_height(button, 44, 0);
        lv_obj_add_style(button, &s_st_button, 0);
        lv_obj_add_style(button, &s_st_button_pressed, LV_STATE_PRESSED);
        if (i == 0) {
            lv_obj_set_style_bg_color(button, lv_color_hex(t->accent), 0);
            lv_obj_set_style_border_color(button, lv_color_hex(t->accent), 0);
        } else if (prompt.options[i].tone != CYD_TONE_DEFAULT) {
            lv_obj_set_style_border_color(button, lv_color_hex(tone_color(prompt.options[i].tone)),
                                          0);
        }
        lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(button, (void *)(intptr_t)i);
        lv_obj_add_event_cb(button, option_event_cb, LV_EVENT_CLICKED, NULL);

        lv_obj_t *label = make_label(button, prompt.options[i].label, &s_st_value);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_20, 0);
        if (i == 0) {
            lv_obj_set_style_text_color(label, lv_color_hex(t->on_accent), 0);
        }
        lv_obj_center(label);
    }

    // Cancel is the last column child, so it stays at the bottom without a computed Y offset.
    lv_obj_t *cancel_row = make_obj(card);
    lv_obj_set_width(cancel_row, LV_PCT(100));
    lv_obj_set_height(cancel_row, 28);
    lv_obj_set_flex_flow(cancel_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(cancel_row, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(cancel_row, 0, 0);
    lv_obj_set_style_bg_opa(cancel_row, LV_OPA_TRANSP, 0);
    lv_obj_t *cancel = make_obj(cancel_row);
    lv_obj_set_size(cancel, 72, 28);
    lv_obj_set_style_bg_opa(cancel, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(cancel, 0, 0);
    lv_obj_set_style_radius(cancel, 0, 0);
    lv_obj_add_flag(cancel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cancel, cancel_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cancel_text = make_label(cancel, "Cancel", &s_st_muted);
    lv_obj_center(cancel_text);

    if (MOTION(MS_MODAL) == 0) {
        lv_obj_set_y(card, 12);
    } else {
        animate_y(card, 60, 12, MOTION(MS_MODAL));
        lv_anim_t fade;
        lv_anim_init(&fade);
        lv_anim_set_var(&fade, s_modal);
        lv_anim_set_values(&fade, LV_OPA_TRANSP, LV_OPA_COVER);
        lv_anim_set_duration(&fade, MOTION(MS_MODAL));
        lv_anim_set_exec_cb(&fade, anim_opa_cb);
        lv_anim_set_path_cb(&fade, lv_anim_path_ease_out);
        lv_anim_start(&fade);
    }
}

// --- thermostat sheet ---------------------------------------------------------------------------
static void build_thermo_modal(void) {
    if (!s_thermo.active) {
        if (s_thermo_modal != NULL) {
            lv_obj_delete_async(s_thermo_modal);
            s_thermo_modal = NULL;
            s_thermo_target_label = NULL;
            s_thermo_minus = NULL;
            s_thermo_plus = NULL;
        }
        return;
    }
    if (s_thermo_modal != NULL) {
        return; // the open sheet is updated in place by thermo_refresh_target()
    }

    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    s_thermo_modal = make_obj(s_screen);
    lv_obj_set_pos(s_thermo_modal, 0, 0);
    lv_obj_set_size(s_thermo_modal, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_bg_color(s_thermo_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_thermo_modal, LV_OPA_40, 0);
    lv_obj_add_flag(s_thermo_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_thermo_modal, thermo_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(s_thermo_modal, LV_OBJ_FLAG_SCROLLABLE);

    const cyd_ui_rect_t rect = cyd_ui_modal_card(BOARD_LCD_H_RES, BOARD_LCD_V_RES, 10, 18);
    lv_obj_t *card = make_obj(s_thermo_modal);
    lv_obj_set_pos(card, rect.x, rect.y);
    lv_obj_set_size(card, rect.w, rect.h);
    lv_obj_add_style(card, &s_st_card, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(t->accent), 0);
    lv_obj_set_style_shadow_width(card, 16, 0);
    lv_obj_set_style_shadow_opa(card, LV_OPA_40, 0);
    lv_obj_set_style_shadow_color(card, lv_color_hex(0x000000), 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE); // swallow backdrop taps
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_style_pad_row(card, 8, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(card, s_thermo.row.label, &s_st_value);
    lv_obj_set_width(title, LV_PCT(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);

    char now_text[48];
    char now_num[24];
    format_milli(s_thermo.row.climate.current_value_m, now_num, sizeof(now_num));
    snprintf(now_text, sizeof(now_text), "Now %s%s%s", now_num,
             s_thermo.row.climate.current_unit[0] != '\0' ? " " : "",
             s_thermo.row.climate.current_unit);
    lv_obj_t *now = make_label(card, now_text, &s_st_muted);
    lv_obj_set_width(now, LV_PCT(100));

    lv_obj_t *target_row = make_obj(card);
    lv_obj_set_width(target_row, LV_PCT(100));
    lv_obj_set_flex_grow(target_row, 1);
    lv_obj_set_flex_flow(target_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(target_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(target_row, 0, 0);
    lv_obj_set_style_bg_opa(target_row, LV_OPA_TRANSP, 0);

    s_thermo_minus = make_obj(target_row);
    lv_obj_set_size(s_thermo_minus, 44, 40);
    lv_obj_add_style(s_thermo_minus, &s_st_button, 0);
    lv_obj_add_style(s_thermo_minus, &s_st_button_pressed, LV_STATE_PRESSED);
    lv_obj_add_flag(s_thermo_minus, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(s_thermo_minus, (void *)(intptr_t)-1);
    lv_obj_add_event_cb(s_thermo_minus, thermo_step_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *minus_label = make_label(s_thermo_minus, LV_SYMBOL_MINUS, &s_st_label);
    lv_obj_set_style_text_font(minus_label, &lv_font_montserrat_20, 0);
    lv_obj_center(minus_label);

    s_thermo_target_label = make_label(target_row, "", &s_st_value);
    lv_obj_set_style_text_color(s_thermo_target_label, lv_color_hex(t->accent), 0);
    lv_obj_set_style_text_font(s_thermo_target_label,
                               t->value_font_px >= 28 ? &lv_font_montserrat_28
                                                      : &lv_font_montserrat_28, 0);

    s_thermo_plus = make_obj(target_row);
    lv_obj_set_size(s_thermo_plus, 44, 40);
    lv_obj_add_style(s_thermo_plus, &s_st_button, 0);
    lv_obj_add_style(s_thermo_plus, &s_st_button_pressed, LV_STATE_PRESSED);
    lv_obj_add_flag(s_thermo_plus, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_user_data(s_thermo_plus, (void *)(intptr_t)+1);
    lv_obj_add_event_cb(s_thermo_plus, thermo_step_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *plus_label = make_label(s_thermo_plus, LV_SYMBOL_PLUS, &s_st_label);
    lv_obj_set_style_text_font(plus_label, &lv_font_montserrat_20, 0);
    lv_obj_center(plus_label);

    lv_obj_t *buttons = make_obj(card);
    lv_obj_set_width(buttons, LV_PCT(100));
    lv_obj_set_height(buttons, 34);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(buttons, 0, 0);
    lv_obj_set_style_pad_column(buttons, 8, 0);
    lv_obj_set_style_bg_opa(buttons, LV_OPA_TRANSP, 0);

    lv_obj_t *cancel = make_obj(buttons);
    lv_obj_set_size(cancel, 84, 32);
    lv_obj_add_style(cancel, &s_st_button, 0);
    lv_obj_add_style(cancel, &s_st_button_pressed, LV_STATE_PRESSED);
    lv_obj_add_flag(cancel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cancel, thermo_cancel_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *cancel_label = make_label(cancel, "Cancel", &s_st_muted);
    lv_obj_center(cancel_label);

    lv_obj_t *apply = make_obj(buttons);
    lv_obj_set_size(apply, 96, 32);
    lv_obj_add_style(apply, &s_st_button, 0);
    lv_obj_add_style(apply, &s_st_button_pressed, LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(apply, lv_color_hex(t->accent), 0);
    lv_obj_set_style_border_color(apply, lv_color_hex(t->accent), 0);
    lv_obj_add_flag(apply, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(apply, thermo_apply_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *apply_label = make_label(apply, "Apply", &s_st_value);
    lv_obj_set_style_text_color(apply_label, lv_color_hex(t->on_accent), 0);
    lv_obj_center(apply_label);

    thermo_refresh_target();
    animate_y(card, 60, rect.y, MOTION(MS_MODAL));
}

// --- entity sheet -------------------------------------------------------------------------------
static void entity_refresh_value(void) {
    if (s_entity_value_label == NULL) {
        return;
    }
    char text[32];
    format_milli(s_entity.value_m, text, sizeof(text));
    lv_label_set_text(s_entity_value_label, text);
    if (s_entity_minus != NULL) {
        if (s_entity.value_m <= s_entity.row.min_m) {
            lv_obj_add_state(s_entity_minus, LV_STATE_DISABLED);
        } else {
            lv_obj_clear_state(s_entity_minus, LV_STATE_DISABLED);
        }
    }
    if (s_entity_plus != NULL) {
        if (s_entity.value_m >= s_entity.row.max_m) {
            lv_obj_add_state(s_entity_plus, LV_STATE_DISABLED);
        } else {
            lv_obj_clear_state(s_entity_plus, LV_STATE_DISABLED);
        }
    }
}

static void build_entity_modal(void) {
    if (!s_entity.active) {
        if (s_entity_modal != NULL) {
            lv_obj_delete_async(s_entity_modal);
            s_entity_modal = NULL;
            s_entity_value_label = NULL;
            s_entity_minus = NULL;
            s_entity_plus = NULL;
        }
        return;
    }
    if (s_entity_modal != NULL) {
        return;  // an open sheet is updated in place by entity_refresh_value()
    }

    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    s_entity_modal = make_obj(s_screen);
    lv_obj_set_pos(s_entity_modal, 0, 0);
    lv_obj_set_size(s_entity_modal, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_bg_color(s_entity_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_entity_modal, LV_OPA_40, 0);
    lv_obj_add_flag(s_entity_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_entity_modal, entity_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(s_entity_modal, LV_OBJ_FLAG_SCROLLABLE);

    const cyd_ui_rect_t rect = cyd_ui_modal_card(BOARD_LCD_H_RES, BOARD_LCD_V_RES, 10, 12);
    lv_obj_t *card = make_obj(s_entity_modal);
    lv_obj_set_pos(card, rect.x, rect.y);
    lv_obj_set_size(card, rect.w, rect.h);
    lv_obj_add_style(card, &s_st_card, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(t->accent), 0);
    lv_obj_set_style_shadow_width(card, 16, 0);
    lv_obj_set_style_shadow_opa(card, LV_OPA_40, 0);
    lv_obj_set_style_shadow_color(card, lv_color_hex(0x000000), 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);  // swallow backdrop taps
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_style_pad_row(card, 4, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(card, s_entity.row.label, &s_st_value);
    lv_obj_set_width(title, LV_PCT(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);

    char state_text[48];
    cyd_entity_state_text(s_entity.row.entity, s_entity.row.value, state_text, sizeof(state_text));
    char sub[128];
    snprintf(sub, sizeof(sub), "%s  %s", s_entity.row.entity, state_text);
    lv_obj_t *state = make_label(card, sub, &s_st_muted_small);
    lv_obj_set_width(state, LV_PCT(100));
    lv_label_set_long_mode(state, LV_LABEL_LONG_DOT);

    if (cyd_entity_is_number(&s_entity.row)) {
        lv_obj_t *target_row = make_obj(card);
        lv_obj_set_width(target_row, LV_PCT(100));
        lv_obj_set_flex_grow(target_row, 1);
        lv_obj_set_flex_flow(target_row, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(target_row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_all(target_row, 0, 0);
        lv_obj_set_style_bg_opa(target_row, LV_OPA_TRANSP, 0);

        s_entity_minus = make_obj(target_row);
        lv_obj_set_size(s_entity_minus, 52, 44);
        lv_obj_add_style(s_entity_minus, &s_st_button, 0);
        lv_obj_add_style(s_entity_minus, &s_st_button_pressed, LV_STATE_PRESSED);
        lv_obj_add_flag(s_entity_minus, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(s_entity_minus, (void *)(intptr_t)-1);
        lv_obj_add_event_cb(s_entity_minus, entity_step_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *minus_label = make_label(s_entity_minus, LV_SYMBOL_MINUS, &s_st_label);
        lv_obj_set_style_text_font(minus_label, &lv_font_montserrat_20, 0);
        lv_obj_center(minus_label);

        s_entity_value_label = make_label(target_row, "", &s_st_value);
        lv_obj_set_style_text_color(s_entity_value_label, lv_color_hex(t->accent), 0);
        lv_obj_set_style_text_font(s_entity_value_label, &lv_font_montserrat_28, 0);

        s_entity_plus = make_obj(target_row);
        lv_obj_set_size(s_entity_plus, 52, 44);
        lv_obj_add_style(s_entity_plus, &s_st_button, 0);
        lv_obj_add_style(s_entity_plus, &s_st_button_pressed, LV_STATE_PRESSED);
        lv_obj_add_flag(s_entity_plus, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(s_entity_plus, (void *)(intptr_t)+1);
        lv_obj_add_event_cb(s_entity_plus, entity_step_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *plus_label = make_label(s_entity_plus, LV_SYMBOL_PLUS, &s_st_label);
        lv_obj_set_style_text_font(plus_label, &lv_font_montserrat_20, 0);
        lv_obj_center(plus_label);
    } else {
        // One button per domain action. Three controls read best as a column; a four-option select
        // becomes a 2x2 grid so no choice hides behind a scroll.
        const bool two_columns = s_entity.action_count > 3;
        lv_obj_t *actions = make_obj(card);
        lv_obj_set_width(actions, LV_PCT(100));
        lv_obj_set_flex_grow(actions, 1);
        lv_obj_set_flex_flow(actions, two_columns ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(actions,
                              two_columns ? LV_FLEX_ALIGN_SPACE_BETWEEN : LV_FLEX_ALIGN_START,
                              LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
        lv_obj_set_style_pad_all(actions, 0, 0);
        lv_obj_set_style_pad_row(actions, 6, 0);
        lv_obj_set_style_pad_column(actions, 6, 0);
        lv_obj_set_style_bg_opa(actions, LV_OPA_TRANSP, 0);
        lv_obj_set_scroll_dir(actions, LV_DIR_VER);
        lv_obj_set_scrollbar_mode(actions, LV_SCROLLBAR_MODE_OFF);

        for (int i = 0; i < s_entity.action_count; i++) {
            lv_obj_t *button = make_obj(actions);
            lv_obj_set_width(button, two_columns ? LV_PCT(48) : LV_PCT(100));
            lv_obj_set_height(button, 34);
            lv_obj_add_style(button, &s_st_button, 0);
            lv_obj_add_style(button, &s_st_button_pressed, LV_STATE_PRESSED);
            lv_obj_set_style_min_height(button, t->min_target, 0);
            if (i == 0) {
                lv_obj_set_style_bg_color(button, lv_color_hex(t->accent), 0);
                lv_obj_set_style_border_color(button, lv_color_hex(t->accent), 0);
            }
            lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
            lv_obj_set_user_data(button, (void *)(intptr_t)i);
            lv_obj_add_event_cb(button, entity_action_cb, LV_EVENT_CLICKED, NULL);

            lv_obj_t *label = make_label(button, s_entity.actions[i].label, &s_st_value);
            lv_obj_set_style_text_font(
                label, two_columns ? &lv_font_montserrat_14 : &lv_font_montserrat_20, 0);
            lv_obj_set_width(label, LV_PCT(90));
            lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
            lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
            if (i == 0) {
                lv_obj_set_style_text_color(label, lv_color_hex(t->on_accent), 0);
            }
            lv_obj_center(label);
        }
    }

    lv_obj_t *buttons = make_obj(card);
    lv_obj_set_width(buttons, LV_PCT(100));
    lv_obj_set_height(buttons, 32);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(buttons, 0, 0);
    lv_obj_set_style_bg_opa(buttons, LV_OPA_TRANSP, 0);
    lv_obj_t *close = make_obj(buttons);
    lv_obj_set_size(close, 84, 30);
    lv_obj_add_style(close, &s_st_button, 0);
    lv_obj_add_style(close, &s_st_button_pressed, LV_STATE_PRESSED);
    lv_obj_add_flag(close, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(close, entity_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *close_label = make_label(close, "Close", &s_st_muted);
    lv_obj_center(close_label);

    entity_refresh_value();
    animate_y(card, 60, rect.y, MOTION(MS_MODAL));
}

// --- timer sheet --------------------------------------------------------------------------------
static void timer_refresh_value(void) {
    if (!s_timer.active) {
        return;
    }
    char text[24];
    timer_value_text(&s_timer.row, text, sizeof(text));
    set_row_text(s_timer_value_label, text, false);
    set_row_text(s_timer_state_label, timer_state_name(s_timer.row.timer.state), false);
    set_row_text(s_timer_title_label, s_timer.row.label, false);
}

static void build_timer_modal(void) {
    if (!s_timer.active) {
        if (s_timer_modal != NULL) {
            lv_obj_delete_async(s_timer_modal);
            s_timer_modal = NULL;
            s_timer_title_label = NULL;
            s_timer_value_label = NULL;
            s_timer_state_label = NULL;
        }
        return;
    }
    if (s_timer_modal != NULL) {
        timer_refresh_value();
        return;
    }

    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    s_timer_modal = make_obj(s_screen);
    lv_obj_set_pos(s_timer_modal, 0, 0);
    lv_obj_set_size(s_timer_modal, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_bg_color(s_timer_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_timer_modal, LV_OPA_40, 0);
    lv_obj_add_flag(s_timer_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_timer_modal, timer_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(s_timer_modal, LV_OBJ_FLAG_SCROLLABLE);

    const cyd_ui_rect_t rect = cyd_ui_modal_card(BOARD_LCD_H_RES, BOARD_LCD_V_RES, 10, 18);
    lv_obj_t *card = make_obj(s_timer_modal);
    lv_obj_set_pos(card, rect.x, rect.y);
    lv_obj_set_size(card, rect.w, rect.h);
    lv_obj_add_style(card, &s_st_card, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(t->accent), 0);
    lv_obj_set_style_shadow_width(card, 16, 0);
    lv_obj_set_style_shadow_opa(card, LV_OPA_40, 0);
    lv_obj_set_style_shadow_color(card, lv_color_hex(0x000000), 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);  // swallow backdrop taps
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_style_pad_row(card, 4, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(card, s_timer.row.label, &s_st_value);
    lv_obj_set_width(title, LV_PCT(100));
    lv_label_set_long_mode(title, LV_LABEL_LONG_DOT);
    s_timer_title_label = title;

    lv_obj_t *state = make_label(card, timer_state_name(s_timer.row.timer.state), &s_st_muted_small);
    lv_obj_set_width(state, LV_PCT(100));
    s_timer_state_label = state;

    lv_obj_t *value = make_label(card, "", &s_st_value);
    lv_obj_set_width(value, LV_PCT(100));
    lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_font(value, &lv_font_montserrat_28, 0);
    lv_obj_set_style_text_color(value, lv_color_hex(t->accent), 0);
    s_timer_value_label = value;

    lv_obj_t *actions = make_obj(card);
    lv_obj_set_width(actions, LV_PCT(100));
    lv_obj_set_flex_grow(actions, 1);
    lv_obj_set_flex_flow(actions, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(actions, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(actions, 0, 0);
    lv_obj_set_style_pad_column(actions, 6, 0);
    lv_obj_set_style_bg_opa(actions, LV_OPA_TRANSP, 0);
    static const char *const op_labels[] = {"Start", "Pause", "Reset"};
    for (int i = 0; i < 3; i++) {
        lv_obj_t *button = make_obj(actions);
        lv_obj_set_flex_grow(button, 1);
        lv_obj_set_height(button, 40);
        lv_obj_add_style(button, &s_st_button, 0);
        lv_obj_add_style(button, &s_st_button_pressed, LV_STATE_PRESSED);
        lv_obj_set_style_min_height(button, t->min_target, 0);
        if (i == 0) {
            lv_obj_set_style_bg_color(button, lv_color_hex(t->accent), 0);
            lv_obj_set_style_border_color(button, lv_color_hex(t->accent), 0);
        }
        lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(button, (void *)(intptr_t)i);
        lv_obj_add_event_cb(button, timer_action_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *label = make_label(button, op_labels[i], &s_st_value);
        lv_obj_set_style_text_font(label, &lv_font_montserrat_14, 0);
        if (i == 0) {
            lv_obj_set_style_text_color(label, lv_color_hex(t->on_accent), 0);
        }
        lv_obj_center(label);
    }

    lv_obj_t *buttons = make_obj(card);
    lv_obj_set_width(buttons, LV_PCT(100));
    lv_obj_set_height(buttons, 30);
    lv_obj_set_flex_flow(buttons, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(buttons, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(buttons, 0, 0);
    lv_obj_set_style_bg_opa(buttons, LV_OPA_TRANSP, 0);
    lv_obj_t *close = make_obj(buttons);
    lv_obj_set_size(close, 84, 30);
    lv_obj_add_style(close, &s_st_button, 0);
    lv_obj_add_style(close, &s_st_button_pressed, LV_STATE_PRESSED);
    lv_obj_add_flag(close, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(close, timer_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *close_label = make_label(close, "Close", &s_st_muted);
    lv_obj_center(close_label);

    timer_refresh_value();
    animate_y(card, 60, rect.y, MOTION(MS_MODAL));
}

// --- message sheet ------------------------------------------------------------------------------
// A message row is a one-glance preview (sender + two lines with an ellipsis). Tapping it opens this
// sheet: sender and device-stamped UTC timestamp in the header, the full untruncated text in a
// scrollable body, and a close icon (a backdrop tap also closes). do_sync refreshes the snapshot and
// rebuilds the sheet if a row_update changes the row while it is open.
static void build_message_modal(void) {
    if (!s_message.active) {
        if (s_message_modal != NULL) {
            lv_obj_delete_async(s_message_modal);
            s_message_modal = NULL;
        }
        return;
    }
    if (s_message_modal != NULL) {
        return;
    }

    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    s_message_modal = make_obj(s_screen);
    lv_obj_set_pos(s_message_modal, 0, 0);
    lv_obj_set_size(s_message_modal, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_bg_color(s_message_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_message_modal, LV_OPA_40, 0);
    lv_obj_add_flag(s_message_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_message_modal, message_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(s_message_modal, LV_OBJ_FLAG_SCROLLABLE);

    const cyd_ui_rect_t rect = cyd_ui_modal_card(BOARD_LCD_H_RES, BOARD_LCD_V_RES, 8, 8);
    lv_obj_t *card = make_obj(s_message_modal);
    lv_obj_set_pos(card, rect.x, rect.y);
    lv_obj_set_size(card, rect.w, rect.h);
    lv_obj_add_style(card, &s_st_card, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(t->accent), 0);
    lv_obj_set_style_shadow_width(card, 16, 0);
    lv_obj_set_style_shadow_opa(card, LV_OPA_40, 0);
    lv_obj_set_style_shadow_color(card, lv_color_hex(0x000000), 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);  // swallow backdrop taps
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(card, 10, 0);
    lv_obj_set_style_pad_row(card, 8, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *header = make_obj(card);
    lv_obj_set_width(header, LV_PCT(100));
    lv_obj_set_height(header, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(header, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(header, 0, 0);
    lv_obj_set_style_pad_column(header, 8, 0);
    lv_obj_set_style_bg_opa(header, LV_OPA_TRANSP, 0);

    lv_obj_t *heading = make_obj(header);
    lv_obj_set_flex_grow(heading, 1);
    lv_obj_set_height(heading, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(heading, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(heading, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(heading, 0, 0);
    lv_obj_set_style_pad_row(heading, 2, 0);
    lv_obj_set_style_bg_opa(heading, LV_OPA_TRANSP, 0);

    lv_obj_t *sender = make_label(heading, s_message.row.message.sender, &s_st_accent);
    lv_obj_set_width(sender, LV_PCT(100));
    lv_label_set_long_mode(sender, LV_LABEL_LONG_DOT);

    char stamp[32];
    cyd_ui_format_timestamp(s_message.row.message.ts, stamp, sizeof(stamp));
    if (stamp[0] != '\0') {
        lv_obj_t *when = make_label(heading, stamp, &s_st_muted_small);
        lv_obj_set_width(when, LV_PCT(100));
    }

    lv_obj_t *close = make_obj(header);
    lv_obj_set_size(close, t->min_target, t->min_target);
    lv_obj_add_style(close, &s_st_button, 0);
    lv_obj_add_style(close, &s_st_button_pressed, LV_STATE_PRESSED);
    lv_obj_add_flag(close, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(close, message_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *close_icon = make_label(close, LV_SYMBOL_CLOSE, &s_st_label);
    lv_obj_center(close_icon);

    const char *text =
        s_message.row.value[0] != '\0' ? s_message.row.value : s_message.row.message.text;
    lv_obj_t *body = make_obj(card);
    lv_obj_set_width(body, LV_PCT(100));
    lv_obj_set_flex_grow(body, 1);
    lv_obj_set_flex_flow(body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(body, 0, 0);
    lv_obj_set_style_pad_right(body, 3, 0);
    lv_obj_set_style_bg_opa(body, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(body, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_scroll_dir(body, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(body, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_add_style(body, &s_st_scrollbar, LV_PART_SCROLLBAR | LV_STATE_DEFAULT);

    lv_obj_t *content = make_label(body, text, &s_st_label);
    lv_obj_set_width(content, LV_PCT(100));
    lv_obj_set_height(content, LV_SIZE_CONTENT);
    lv_label_set_long_mode(content, LV_LABEL_LONG_WRAP);

    animate_y(card, 60, rect.y, MOTION(MS_MODAL));
}

// --- status sheet -------------------------------------------------------------------------------
// Returns the value label so a sheet can refresh a frequently-changing row in place.
static lv_obj_t *add_info_row(lv_obj_t *parent, const char *label, const char *value,
                              uint32_t value_color) {
    lv_obj_t *row = make_obj(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, 18);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_CLICKABLE);
    make_label(row, label, &s_st_muted_small);
    lv_obj_t *v = make_label(row, value, &s_st_small);
    lv_obj_set_flex_grow(v, 1);
    lv_obj_set_style_text_align(v, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_set_style_text_color(v, lv_color_hex(value_color), 0);
    lv_label_set_long_mode(v, LV_LABEL_LONG_DOT);
    return v;
}

// Refreshes the three sheet rows that change on a heartbeat without rebuilding the sheet. The other
// rows change only with network/HA/prompt identity, which the rebuild signature already covers.
static void refresh_status_modal_values(void) {
    if (s_status_modal == NULL) {
        return;
    }
    char line[128];
    if (s_status_fw_value != NULL) {
        snprintf(line, sizeof(line), "%s  rev %lu", s_status.fw[0] != '\0' ? s_status.fw : "0",
                 (unsigned long)cyd_model_rev());
        set_row_text(s_status_fw_value, line, false);
    }
    if (s_status_uptime_value != NULL) {
        char uptime[24];
        cyd_ui_format_uptime(s_status.uptime_sec, uptime, sizeof(uptime));
        set_row_text(s_status_uptime_value, uptime, false);
    }
    if (s_status_heap_value != NULL) {
        snprintf(line, sizeof(line), "%d KB / %d KB", s_status.heap_kb, s_status.free_block_kb);
        set_row_text(s_status_heap_value, line, false);
    }
}

static void build_status_modal(void) {
    if (!s_status_modal_open) {
        if (s_status_modal != NULL) {
            lv_obj_delete_async(s_status_modal);
            s_status_modal = NULL;
            s_status_modal_sig = 0;
            s_status_fw_value = NULL;
            s_status_uptime_value = NULL;
            s_status_heap_value = NULL;
        }
        return;
    }

    cyd_prompt_t prompt;
    const bool pending = cyd_prompt_snapshot(&prompt) && prompt.active;
    // Rebuild only when the sheet's identity/layout changes; heap/uptime/rev refresh in place.
    const cyd_ui_sheet_sig_t sheet = {
        .wifi = s_status.wifi,
        .ha = s_status.ha,
        .prompt_active = pending,
        .prompt_id = pending ? (int)prompt.id : 0,
        .ssid = s_status.ssid,
        .ip = s_status.ip,
        .hostname = s_status.hostname,
        .fw = s_status.fw,
        .ha_url = s_status.ha_url,
    };
    const uint32_t sig = cyd_ui_sheet_rebuild_sig(&sheet);
    if (s_status_modal != NULL && sig == s_status_modal_sig) {
        refresh_status_modal_values();
        return;
    }
    s_status_modal_sig = sig;
    if (s_status_modal != NULL) {
        lv_obj_delete_async(s_status_modal);
        s_status_modal = NULL;
        s_status_fw_value = NULL;
        s_status_uptime_value = NULL;
        s_status_heap_value = NULL;
    }

    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    s_status_modal = make_obj(s_screen);
    lv_obj_set_pos(s_status_modal, 0, 0);
    lv_obj_set_size(s_status_modal, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_bg_color(s_status_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_status_modal, LV_OPA_40, 0);
    lv_obj_add_flag(s_status_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_status_modal, status_modal_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(s_status_modal, LV_OBJ_FLAG_SCROLLABLE);

    const cyd_ui_rect_t rect = cyd_ui_modal_card(BOARD_LCD_H_RES, BOARD_LCD_V_RES, 8, 8);
    lv_obj_t *card = make_obj(s_status_modal);
    lv_obj_set_pos(card, rect.x, rect.y);
    lv_obj_set_size(card, rect.w, rect.h);
    lv_obj_add_style(card, &s_st_card, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(t->border), 0);
    lv_obj_set_style_shadow_width(card, 16, 0);
    lv_obj_set_style_shadow_opa(card, LV_OPA_40, 0);
    lv_obj_set_style_shadow_color(card, lv_color_hex(0x000000), 0);
    lv_obj_add_flag(card, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(card, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_all(card, 8, 0);
    lv_obj_set_style_pad_row(card, 1, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(card, "DEVICE", &s_st_accent);
    lv_obj_set_width(title, LV_PCT(100));
    lv_obj_set_style_text_letter_space(title, 1, 0);

    char line[128];
    add_info_row(card, "SSID", s_status.ssid[0] != '\0' ? s_status.ssid : "-", t->text);
    // Hostname and address share one row: the sheet has no vertical room for a ninth line, and the
    // discovery name is most useful right next to the IP it resolves to.
    if (s_status.wifi) {
        snprintf(line, sizeof(line), "%s (%s)", s_status.hostname, s_status.ip);
    } else {
        snprintf(line, sizeof(line), "%s (offline)", s_status.hostname);
    }
    add_info_row(card, "Network", line, s_status.wifi ? t->text : t->err);
    snprintf(line, sizeof(line), "%s  rev %lu", s_status.fw[0] != '\0' ? s_status.fw : "0",
             (unsigned long)cyd_model_rev());
    s_status_fw_value = add_info_row(card, "Firmware", line, t->text);
    char uptime[24];
    cyd_ui_format_uptime(s_status.uptime_sec, uptime, sizeof(uptime));
    s_status_uptime_value = add_info_row(card, "Uptime", uptime, t->text);
    snprintf(line, sizeof(line), "%d KB / %d KB", s_status.heap_kb, s_status.free_block_kb);
    s_status_heap_value = add_info_row(card, "Heap free/block", line, t->text);
    add_info_row(card, "Home Assistant", s_status.ha ? "up" : "down",
                 s_status.ha ? t->ok : t->muted);
    add_info_row(card, "HA URL", s_status.ha_url[0] != '\0' ? s_status.ha_url : "(not configured)",
                 t->text_muted);
    if (pending) {
        snprintf(line, sizeof(line), "yes  (#%lu)", (unsigned long)prompt.id);
    } else {
        snprintf(line, sizeof(line), "none");
    }
    add_info_row(card, "Prompt", line, pending ? t->warn : t->text_muted);

    lv_obj_t *close_row = make_obj(card);
    lv_obj_set_width(close_row, LV_PCT(100));
    lv_obj_set_flex_grow(close_row, 1);
    lv_obj_set_flex_flow(close_row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(close_row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_END,
                          LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_all(close_row, 0, 0);
    lv_obj_set_style_bg_opa(close_row, LV_OPA_TRANSP, 0);
    lv_obj_t *close = make_obj(close_row);
    lv_obj_set_size(close, LV_PCT(100), 28);
    lv_obj_add_style(close, &s_st_button, 0);
    lv_obj_add_style(close, &s_st_button_pressed, LV_STATE_PRESSED);
    lv_obj_add_flag(close, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(close, status_modal_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *close_label = make_label(close, "Close", &s_st_muted);
    lv_obj_center(close_label);
}

// --- toast --------------------------------------------------------------------------------------
static bool toast_active(void) {
    return s_toast_text[0] != '\0' && (int32_t)(s_toast_until_ms - cyd_events_now_ms()) > 0;
}

static void build_toast(void) {
    if (!toast_active()) {
        if (s_toast != NULL) {
            lv_obj_delete_async(s_toast);
            s_toast = NULL;
        }
        return;
    }
    if (s_toast != NULL) {
        return;
    }
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    const int text_w = (int)strlen(s_toast_text) * 7 + 28;
    int width = text_w < 96 ? 96 : text_w;
    const int max_w = BOARD_LCD_H_RES - 24;
    if (width > max_w) {
        width = max_w;
    }
    const int height = 28;
    const int y = BOARD_LCD_V_RES - t->strip_height - height - 4;
    s_toast = make_obj(s_screen);
    lv_obj_set_pos(s_toast, (BOARD_LCD_H_RES - width) / 2, y);
    lv_obj_set_size(s_toast, width, height);
    lv_obj_add_style(s_toast, &s_st_card, 0);
    lv_obj_clear_flag(s_toast, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *stripe = make_obj(s_toast);
    lv_obj_set_pos(stripe, 0, 0);
    lv_obj_set_size(stripe, 3, height);
    lv_obj_set_style_bg_color(stripe, lv_color_hex(tone_color(s_toast_tone)), 0);
    lv_obj_set_style_bg_opa(stripe, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(stripe, 0, 0);
    lv_obj_clear_flag(stripe, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_t *label = make_label(s_toast, s_toast_text, &s_st_small);
    lv_obj_set_width(label, width - 18);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_center(label);
}

// --- change signature ---------------------------------------------------------------------------
// The mixing itself (cyd_ui_sig_mix/cyd_ui_sig_str) is pure and lives in ui_sig_logic.h so the
// status-input choices below are host-tested.
static uint32_t compute_sig(void) {
    uint32_t hash = 2166136261u;
    hash = cyd_ui_sig_mix(hash, cyd_model_struct_gen());
    hash = cyd_ui_sig_mix(hash, cyd_model_rev());
    hash = cyd_ui_sig_mix(hash, (uint32_t)s_theme);
    hash = cyd_ui_sig_mix(hash, s_theme_override_active ? (1u + (uint32_t)s_theme_override) : 0u);
    // Strip / status dot / badge only (M3). Heap, IP, SSID and HA URL are status-sheet-only and
    // would otherwise force a model snapshot on every heartbeat.
    hash = cyd_ui_main_status_sig(hash, s_status.wifi, s_status.ha);
    // The clock row renders the display policy's UTC offset, so a tz change must repaint the rows
    // (a heartbeat status refresh otherwise leaves a stale clock until the 1 Hz tick).
    hash = cyd_ui_sig_mix(hash, (uint32_t)(uint16_t)s_status.tz_offset_min);

    cyd_prompt_t prompt;
    const bool pending = cyd_prompt_snapshot(&prompt) && prompt.active;
    hash = cyd_ui_sig_mix(hash, pending ? 1u : 0u);
    if (pending) {
        hash = cyd_ui_sig_mix(hash, prompt.id);
        hash = cyd_ui_sig_mix(hash, prompt.answered ? 1u : 0u);
        hash = cyd_ui_sig_mix(hash, prompt.urgent ? 1u : 0u);
        hash = cyd_ui_sig_mix(hash, prompt.replaced ? 1u : 0u);
    }

    cyd_alert_t alerts[CYD_ALERTS_MAX];
    const int alert_count = cyd_alerts_active(alerts, CYD_ALERTS_MAX);
    hash = cyd_ui_sig_mix(hash, (uint32_t)alert_count);
    for (int i = 0; i < alert_count; i++) {
        hash = cyd_ui_sig_mix(hash, alerts[i].id);
        hash = cyd_ui_sig_mix(hash, (uint32_t)alerts[i].tone);
        hash = cyd_ui_sig_mix(hash, alerts[i].sticky ? 1u : 0u);
    }

    char presence[80];
    if (cyd_presence_text(presence, sizeof(presence))) {
        hash = cyd_ui_sig_str(hash, presence);
    } else {
        hash = cyd_ui_sig_mix(hash, 0x1234u);
    }

    hash = cyd_ui_sig_mix(hash, s_status_modal_open ? 1u : 0u);
    hash = cyd_ui_sig_mix(hash, s_thermo.active ? 1u : 0u);
    if (s_thermo.active) {
        hash = cyd_ui_sig_str(hash, s_thermo.row_id);
        hash = cyd_ui_sig_mix(hash, (uint32_t)s_thermo.target_m);
    }
    hash = cyd_ui_sig_mix(hash, s_entity.active ? 1u : 0u);
    if (s_entity.active) {
        hash = cyd_ui_sig_str(hash, s_entity.row_id);
        hash = cyd_ui_sig_str(hash, s_entity.row.value);
        hash = cyd_ui_sig_mix(hash, (uint32_t)s_entity.value_m);
    }
    // Only open/close identity: row changes refresh the snapshot in do_sync() before rebuilding.
    hash = cyd_ui_sig_mix(hash, s_message.active ? 1u : 0u);
    if (s_message.active) {
        hash = cyd_ui_sig_str(hash, s_message.row_id);
    }
    hash = cyd_ui_sig_mix(hash, s_timer.active ? 1u : 0u);
    if (s_timer.active) {
        hash = cyd_ui_sig_str(hash, s_timer.row_id);
    }
    hash = cyd_ui_sig_mix(hash, toast_active() ? 1u : 0u);
    if (toast_active()) {
        hash = cyd_ui_sig_str(hash, s_toast_text);
    }
    return hash != 0 ? hash : 1u;
}

// --- public modal controls ----------------------------------------------------------------------
void cyd_ui_open_climate_modal(const cyd_row_t *row) {
    if (row == NULL || row->type != CYD_ROW_CLIMATE) {
        return;
    }
    if (s_thermo_modal != NULL) {
        lv_obj_delete_async(s_thermo_modal);
        s_thermo_modal = NULL;
        s_thermo_target_label = NULL;
        s_thermo_minus = NULL;
        s_thermo_plus = NULL;
    }
    s_thermo.active = true;
    s_thermo.row = *row;
    snprintf(s_thermo.row_id, sizeof(s_thermo.row_id), "%s", row->id);
    s_thermo.target_m = cyd_ui_clamp_milli(row->climate.target_value_m, row->min_m, row->max_m,
                                           row->step_m);
    cyd_ui_sync(true);
}

void cyd_ui_open_entity_modal(const cyd_row_t *row) {
    if (row == NULL || row->type != CYD_ROW_ENTITY) {
        return;
    }
    if (s_entity_modal != NULL) {
        lv_obj_delete_async(s_entity_modal);
        s_entity_modal = NULL;
        s_entity_value_label = NULL;
        s_entity_minus = NULL;
        s_entity_plus = NULL;
    }
    s_entity.active = true;
    s_entity.row = *row;
    snprintf(s_entity.row_id, sizeof(s_entity.row_id), "%s", row->id);
    s_entity.value_m = row->value_m;
    // Resolve against the snapshot: a select action's label must point into s_entity.row, not at
    // the caller's copy, because the sheet outlives this call.
    s_entity.action_count =
        cyd_entity_actions(&s_entity.row, s_entity.actions, CYD_ENTITY_OPTIONS_MAX);
    cyd_ui_sync(true);
}

void cyd_ui_open_message_modal(const cyd_row_t *row) {
    if (row == NULL || row->type != CYD_ROW_MESSAGE) {
        return;
    }
    if (s_message_modal != NULL) {
        lv_obj_delete_async(s_message_modal);
        s_message_modal = NULL;
    }
    s_message.active = true;
    s_message.row = *row;
    snprintf(s_message.row_id, sizeof(s_message.row_id), "%s", row->id);
    cyd_ui_sync(true);
}

void cyd_ui_open_timer_modal(const cyd_row_t *row) {
    if (row == NULL || row->type != CYD_ROW_TIMER) {
        return;
    }
    if (s_timer_modal != NULL) {
        lv_obj_delete_async(s_timer_modal);
        s_timer_modal = NULL;
        s_timer_title_label = NULL;
        s_timer_value_label = NULL;
        s_timer_state_label = NULL;
    }
    s_timer.active = true;
    s_timer.row = *row;
    snprintf(s_timer.row_id, sizeof(s_timer.row_id), "%s", row->id);
    cyd_ui_sync(true);
}

void cyd_ui_open_status_modal(void) {
    s_status_modal_open = true;
}
void cyd_ui_close_status_modal(void) {
    s_status_modal_open = false;
}

void cyd_ui_toast(const char *text, cyd_tone_t tone) {
    if (s_toast != NULL) {
        lv_obj_delete_async(s_toast);
        s_toast = NULL;
    }
    snprintf(s_toast_text, sizeof(s_toast_text), "%s", text != NULL ? text : "");
    s_toast_tone = tone;
    s_toast_until_ms = cyd_events_now_ms() + 2000u;
}

// Requested from a non-LVGL task (the HA worker) when a queued tap action fails. Touching LVGL
// directly from that task would race the renderer, so copy the text under the port lock and let
// LVGL's async mechanism run the real toast on the LVGL task (the same pattern as /debug/click).
static char s_deferred_toast_text[32];
static cyd_tone_t s_deferred_toast_tone;

static void deferred_toast_cb(void *arg) {
    (void)arg;
    cyd_ui_toast(s_deferred_toast_text, s_deferred_toast_tone);
    cyd_ui_sync(true);
}

void cyd_ui_toast_async(const char *text, cyd_tone_t tone) {
    if (text == NULL) {
        return;
    }
    if (!lvgl_port_lock(1000)) {
        return;
    }
    snprintf(s_deferred_toast_text, sizeof(s_deferred_toast_text), "%s", text);
    s_deferred_toast_tone = tone;
    lv_async_call(deferred_toast_cb, NULL);
    lvgl_port_unlock();
}

bool cyd_ui_debug_control(const char *action) {
    if (action == NULL) {
        return false;
    }
    if (strcmp(action, "status") == 0) {
        s_status_modal_open = !s_status_modal_open;
        cyd_ui_sync(true);
        return true;
    }
    if (strcmp(action, "thermo-plus") == 0 || strcmp(action, "thermo-minus") == 0) {
        if (!s_thermo.active) {
            return true;
        }
        const int dir = action[7] == 'p' ? +1 : -1;
        s_thermo.target_m = cyd_ui_step_milli(s_thermo.target_m, dir, s_thermo.row.min_m,
                                              s_thermo.row.max_m, s_thermo.row.step_m);
        thermo_refresh_target();
        cyd_ui_sync(true);
        return true;
    }
    if (strcmp(action, "thermo-apply") == 0) {
        if (s_thermo.active) {
            thermo_apply_cb(NULL);
        }
        return true;
    }
    if (strcmp(action, "thermo-cancel") == 0) {
        if (s_thermo.active) {
            thermo_cancel_cb(NULL);
        }
        return true;
    }
    // Entity sheet pseudo ids: entity-a<0-3> presses one action button, entity-minus/plus steps the
    // numeric sheet, entity-close closes it. /debug/click drives these on a development build.
    if (strcmp(action, "entity-close") == 0) {
        if (s_entity.active) {
            entity_close_cb(NULL);
        }
        return true;
    }
    if (strcmp(action, "entity-minus") == 0 || strcmp(action, "entity-plus") == 0) {
        if (s_entity.active) {
            entity_step(action[7] == 'p' ? +1 : -1);
        }
        return true;
    }
    if (strncmp(action, "entity-a", 8) == 0) {
        const int index = action[8] - '0';
        if (s_entity.active && action[8] >= '0' && action[8] <= '9' && action[9] == '\0') {
            entity_dispatch(index);
        }
        return true;
    }
    if (strcmp(action, "message-close") == 0) {
        if (s_message.active) {
            message_close_cb(NULL);
        }
        return true;
    }
    // Timer sheet pseudo ids: timer-start / timer-pause / timer-reset press a button, timer-close
    // closes the sheet. /debug/click drives these on a development build.
    if (strcmp(action, "timer-close") == 0) {
        if (s_timer.active) {
            timer_close_cb(NULL);
        }
        return true;
    }
    if (strcmp(action, "timer-start") == 0 || strcmp(action, "timer-pause") == 0 ||
        strcmp(action, "timer-reset") == 0) {
        if (s_timer.active) {
            const int op = action[6] == 's' ? CYD_TIMER_OP_START
                          : action[6] == 'p' ? CYD_TIMER_OP_PAUSE
                                             : CYD_TIMER_OP_RESET;
            timer_dispatch(op);
        }
        return true;
    }
    return false;
}

// --- sync ---------------------------------------------------------------------------------------
static void do_sync(void) {
    const uint32_t sig = compute_sig();
    // The 2 s heartbeat calls here unconditionally; when nothing that affects the pixels changed,
    // skip the whole build so a static screen does not flicker. The open status sheet still gets
    // its in-place heap/uptime/rev refresh from its own inputs (M3/M7), without a model snapshot.
    if (s_screen != NULL && s_have_sig && sig == s_last_sig) {
        if (s_status_modal_open) {
            build_status_modal();
        }
        return;
    }
    const uint32_t gen = cyd_model_struct_gen();
    const uint32_t rev = cyd_model_rev();
    cyd_model_snapshot(&s_view);
    bool theme_changed = false;
    const cyd_theme_t effective_theme = s_theme_override_active ? s_theme_override : s_view.theme;
    if (effective_theme != s_theme) {
        s_theme = effective_theme;
        styles_apply(s_theme);
        theme_changed = true;
    }
    // The clock row follows the display policy's UTC offset; a tz change must repaint the rows.
    const int16_t tz = s_status.tz_offset_min;
    const bool tz_changed = !s_have_tz || tz != s_last_tz;
    s_last_tz = tz;
    s_have_tz = true;
    if (gen != s_struct_gen || s_screen == NULL || theme_changed) {
        s_struct_gen = gen;
        build_screen();
        s_last_rev = rev;
    } else if (rev != s_last_rev || tz_changed) {
        // Only a model value change (or the tz offset the clock renders) touches the rows; a
        // heap/WiFi status change does not.
        update_row_values(rev != s_last_rev);
        s_last_rev = rev;
    }
    // An open message sheet follows its row: a row_update while it is open refreshes the snapshot
    // and rebuilds the sheet instead of leaving stale text on screen.
    if (s_message.active && s_message_modal != NULL) {
        for (int i = 0; i < s_view.row_count; i++) {
            const cyd_row_t *row = &s_view.rows[i];
            if (strcmp(row->id, s_message.row_id) != 0 || row->type != CYD_ROW_MESSAGE) {
                continue;
            }
            const bool same = strcmp(row->message.sender, s_message.row.message.sender) == 0 &&
                              strcmp(row->message.text, s_message.row.message.text) == 0 &&
                              strcmp(row->value, s_message.row.value) == 0 &&
                              row->message.ts == s_message.row.message.ts;
            if (!same) {
                s_message.row = *row;
                lv_obj_delete_async(s_message_modal);
                s_message_modal = NULL;
            }
            break;
        }
    }
    // An open timer sheet follows its row's state and label (model rev changed above).
    if (s_timer.active) {
        for (int i = 0; i < s_view.row_count; i++) {
            const cyd_row_t *row = &s_view.rows[i];
            if (row->type == CYD_ROW_TIMER && strcmp(row->id, s_timer.row_id) == 0) {
                s_timer.row = *row;
                break;
            }
        }
    }
    update_strip();
    build_banner();
    build_modal();
    build_thermo_modal();
    build_entity_modal();
    build_timer_modal();
    build_message_modal();
    build_status_modal();
    build_toast();
    s_last_sig = sig;
    s_have_sig = true;
}

void cyd_ui_sync(bool already_locked) {
    if (!already_locked) {
        if (!lvgl_port_lock(2000)) {
            ESP_LOGW(TAG, "lvgl lock unavailable");
            return;
        }
    }
    do_sync();
    if (!already_locked) {
        lvgl_port_unlock();
    }
}

void cyd_ui_set_action_cb(cyd_ui_action_cb_t cb) {
    s_action_cb = cb;
}

void cyd_ui_set_climate_cb(cyd_ui_climate_cb_t cb) {
    s_climate_cb = cb;
}

void cyd_ui_set_scene_cb(cyd_ui_scene_cb_t cb) {
    s_scene_cb = cb;
}

void cyd_ui_set_entity_cb(cyd_ui_entity_cb_t cb) {
    s_entity_cb = cb;
}

void cyd_ui_set_timer_cb(cyd_ui_timer_cb_t cb) {
    s_timer_cb = cb;
}

// 1 Hz repaint of derived time text (timer countdowns): reads the live model snapshot and the
// monotonic/wall clocks, never the model lock's write path, so no rev or flash write is involved.
static void countdown_tick_cb(lv_timer_t *timer) {
    (void)timer;
    for (int i = 0; i < s_view.row_count; i++) {
        const cyd_row_t *row = &s_view.rows[i];
        if (row->type == CYD_ROW_TIMER) {
            char text[24];
            timer_value_text(row, text, sizeof(text));
            set_row_text(s_row_value[i], text, false);
        } else if (row->type == CYD_ROW_CLOCK) {
            char time_text[16];
            char date_text[24];
            clock_row_text(row, time_text, sizeof(time_text), date_text, sizeof(date_text));
            set_row_text(s_row_value[i], time_text, false);
            set_row_text(s_clock_date[i], date_text, false);
        }
    }
    if (s_timer.active) {
        timer_refresh_value();
    }
    if (s_strip_clock != NULL) {
        char datetime[32];
        footer_datetime_text(datetime, sizeof(datetime));
        set_row_text(s_strip_clock, datetime, false);
    }
}

void cyd_ui_set_status(const cyd_ui_status_t *status) {
    // Called from the heartbeat task; the renderer and the 1 Hz tick read s_status (tz offset,
    // wifi/ha flags), so the copy takes the LVGL lock. If the lock is busy the heartbeat's next
    // tick retries with fresh values.
    if (!lvgl_port_lock(2000)) {
        return;
    }
    s_status = *status;
    lvgl_port_unlock();
}

bool cyd_ui_set_theme_override(bool active, cyd_theme_t theme) {
    if (!lvgl_port_lock(2000)) {
        return false;
    }
    s_theme_override_active = active;
    s_theme_override = theme;
    lvgl_port_unlock();
    // Repaint now instead of relying on the caller's next sync (the heartbeat also calls one, but
    // the override must apply on the same tick regardless of call order).
    cyd_ui_sync(false);
    return true;
}

void cyd_ui_init(void) {
    memset(&s_status, 0, sizeof(s_status));
    memset(s_row_label, 0, sizeof(s_row_label));
    memset(s_row_value, 0, sizeof(s_row_value));
    memset(s_row_dot, 0, sizeof(s_row_dot));
    memset(s_row_pill, 0, sizeof(s_row_pill));
    memset(s_row_knob, 0, sizeof(s_row_knob));
    memset(s_row_knob_text, 0, sizeof(s_row_knob_text));
    memset(s_climate_cur, 0, sizeof(s_climate_cur));
    memset(s_climate_target, 0, sizeof(s_climate_target));
    memset(s_multi_label, 0, sizeof(s_multi_label));
    memset(s_multi_value, 0, sizeof(s_multi_value));
    memset(s_msg_sender, 0, sizeof(s_msg_sender));
    memset(s_msg_text, 0, sizeof(s_msg_text));
    memset(s_clock_date, 0, sizeof(s_clock_date));
    s_screen = NULL;
    s_rows = NULL;
    s_strip = NULL;
    s_strip_clock = NULL;
    s_struct_gen = 0;
    s_theme = (cyd_theme_t)-1;
    s_theme_override_active = false;
    s_theme_override = CYD_THEME_SLATE;
    s_have_sig = false;
    s_last_sig = 0;
    s_last_rev = 0;
    s_last_tz = 0;
    s_have_tz = false;
    s_status_modal = NULL;
    s_status_modal_open = false;
    s_status_modal_sig = 0;
    s_status_fw_value = NULL;
    s_status_uptime_value = NULL;
    s_status_heap_value = NULL;
    s_toast = NULL;
    s_toast_text[0] = '\0';
    s_thermo_modal = NULL;
    memset(&s_thermo, 0, sizeof(s_thermo));
    s_entity_modal = NULL;
    s_entity_value_label = NULL;
    s_entity_minus = NULL;
    s_entity_plus = NULL;
    memset(&s_entity, 0, sizeof(s_entity));
    s_message_modal = NULL;
    memset(&s_message, 0, sizeof(s_message));
    s_timer_modal = NULL;
    s_timer_title_label = NULL;
    s_timer_value_label = NULL;
    s_timer_state_label = NULL;
    memset(&s_timer, 0, sizeof(s_timer));
    if (s_countdown_timer == NULL) {
        s_countdown_timer = lv_timer_create(countdown_tick_cb, 1000, NULL);
    }
    cyd_ui_sync(false);
    ESP_LOGI(TAG, "renderer ready (%dx%d, theme=%s)", BOARD_LCD_H_RES, BOARD_LCD_V_RES,
             cyd_theme_name(s_theme));
}
