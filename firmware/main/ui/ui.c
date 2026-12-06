#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "esp_lvgl_port.h"
#include "esp_log.h"
#include "events.h"
#include "lvgl.h"
#include "ui/theme.h"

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
static uint32_t s_struct_gen;

static lv_obj_t *s_screen;
static lv_obj_t *s_rows;
static lv_obj_t *s_strip;
static lv_obj_t *s_strip_left;
static lv_obj_t *s_strip_title;
static lv_obj_t *s_strip_dot;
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

static lv_obj_t *s_row_label[CYD_MAX_ROWS];
static lv_obj_t *s_row_value[CYD_MAX_ROWS];
static lv_obj_t *s_row_dot[CYD_MAX_ROWS];
static lv_obj_t *s_row_pill[CYD_MAX_ROWS];
static lv_obj_t *s_row_knob[CYD_MAX_ROWS];
static lv_obj_t *s_row_knob_text[CYD_MAX_ROWS];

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
    const int32_t abs_value = milli < 0 ? -milli : milli;
    const int32_t whole = abs_value / 1000;
    int32_t fraction = abs_value % 1000;
    char frac[4] = "";
    if (fraction != 0) {
        frac[0] = (char)('0' + (fraction / 100));
        frac[1] = (char)('0' + ((fraction / 10) % 10));
        frac[2] = (char)('0' + (fraction % 10));
        frac[3] = '\0';
        for (int i = 2; i >= 0 && frac[i] == '0'; i--) {
            frac[i] = '\0';
        }
    }
    snprintf(out, cap, "%s%ld%s%s", milli < 0 ? "-" : "", (long)whole,
             frac[0] != '\0' ? "." : "", frac);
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
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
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

static void build_row(lv_obj_t *parent, int index) {
    const cyd_row_t *row = &s_view.rows[index];
    const cyd_ui_tokens_t *t = cyd_ui_tokens(s_theme);
    s_row_label[index] = NULL;
    s_row_value[index] = NULL;
    s_row_dot[index] = NULL;
    s_row_pill[index] = NULL;
    s_row_knob[index] = NULL;
    s_row_knob_text[index] = NULL;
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

    if (row->type != CYD_ROW_STEPPER) {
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
    lv_obj_set_width(right, 150);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(right, 4, 0);
    lv_obj_set_height(right, LV_PCT(100));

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

    build_status_strip();

    s_banner = NULL;
    s_modal = NULL;
    s_banner_sig[0] = '\0';
    s_modal_sig[0] = '\0';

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
        lv_label_set_text(s_strip_title, s_view.title[0] != '\0' ? s_view.title : "cyd4agents");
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
            lv_label_set_text(s_strip_presence, presence);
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

// --- sync ---------------------------------------------------------------------------------------
static void do_sync(void) {
    const uint32_t gen = cyd_model_struct_gen();
    cyd_model_snapshot(&s_view);
    bool theme_changed = false;
    if (s_view.theme != s_theme) {
        s_theme = s_view.theme;
        styles_apply(s_theme);
        theme_changed = true;
    }
    if (gen != s_struct_gen || s_screen == NULL || theme_changed) {
        s_struct_gen = gen;
        build_screen();
    } else {
        update_row_values(true);
    }
    update_strip();
    build_banner();
    build_modal();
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

void cyd_ui_set_status(const cyd_ui_status_t *status) {
    s_status = *status;
}

void cyd_ui_init(void) {
    memset(&s_status, 0, sizeof(s_status));
    memset(s_row_label, 0, sizeof(s_row_label));
    memset(s_row_value, 0, sizeof(s_row_value));
    memset(s_row_dot, 0, sizeof(s_row_dot));
    memset(s_row_pill, 0, sizeof(s_row_pill));
    memset(s_row_knob, 0, sizeof(s_row_knob));
    memset(s_row_knob_text, 0, sizeof(s_row_knob_text));
    s_screen = NULL;
    s_rows = NULL;
    s_strip = NULL;
    s_struct_gen = 0;
    s_theme = (cyd_theme_t)-1;
    cyd_ui_sync(false);
    ESP_LOGI(TAG, "renderer ready (%dx%d, theme=%s)", BOARD_LCD_H_RES, BOARD_LCD_V_RES,
             cyd_theme_name(s_theme));
}
