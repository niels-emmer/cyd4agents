#include "ui.h"

#include <stdio.h>
#include <string.h>

#include "board.h"
#include "esp_lvgl_port.h"
#include "esp_log.h"
#include "events.h"
#include "lvgl.h"

static const char *TAG = "ui";

#define COL_BG 0x0b0f14
#define COL_PANEL 0x141b23
#define COL_BORDER 0x2a3946
#define COL_TEXT 0xe6edf3
#define COL_MUTED 0x8b9aab
#define COL_ACCENT 0x22d3ee
#define COL_OK 0x22c55e
#define COL_WARN 0xf59e0b
#define COL_ERR 0xef4444

#define TITLE_H 30
#define STRIP_H 18
#define ROWS_TOP_GAP 4
#define ROWS_TOP (CYD_UI_TITLE_BAR ? TITLE_H + ROWS_TOP_GAP : ROWS_TOP_GAP)
#define ROWS_H (BOARD_LCD_V_RES - ROWS_TOP - STRIP_H - 2)

static cyd_ui_action_cb_t s_action_cb;
static cyd_ui_status_t s_status;
static cyd_screen_t s_view;
static uint32_t s_struct_gen;

static lv_obj_t *s_screen;
static lv_obj_t *s_strip_left;
static lv_obj_t *s_strip_presence;
static lv_obj_t *s_banner;
static lv_obj_t *s_modal;
static char s_modal_sig[48];
static char s_banner_sig[48];

static lv_obj_t *s_row_label[CYD_MAX_ROWS];
static lv_obj_t *s_row_value[CYD_MAX_ROWS];
static lv_obj_t *s_row_pill[CYD_MAX_ROWS];

static uint32_t tone_color(cyd_tone_t tone) {
    switch (tone) {
        case CYD_TONE_OK: return COL_OK;
        case CYD_TONE_WARN: return COL_WARN;
        case CYD_TONE_ERR: return COL_ERR;
        case CYD_TONE_MUTED: return COL_MUTED;
        case CYD_TONE_DEFAULT:
        default: return COL_TEXT;
    }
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
    (void)event;
    cyd_alert_t alerts[CYD_ALERTS_MAX];
    const int count = cyd_alerts_active(alerts, CYD_ALERTS_MAX);
    if (count > 0) {
        cyd_alerts_dismiss(alerts[0].id, true);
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

static lv_obj_t *make_panel(lv_obj_t *parent, int x, int y, int w, int h) {
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_bg_color(obj, lv_color_hex(COL_PANEL), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(obj, 1, 0);
    lv_obj_set_style_border_color(obj, lv_color_hex(COL_BORDER), 0);
    lv_obj_set_style_radius(obj, 8, 0);
    lv_obj_set_style_pad_all(obj, 0, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE);
    return obj;
}

static lv_obj_t *make_label(lv_obj_t *parent, const char *text, const lv_font_t *font,
                            uint32_t color) {
    lv_obj_t *label = lv_label_create(parent);
    lv_label_set_text(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_set_style_text_color(label, lv_color_hex(color), 0);
    return label;
}

static void update_row_values(void) {
    for (int i = 0; i < s_view.row_count; i++) {
        const cyd_row_t *row = &s_view.rows[i];
        if (s_row_label[i] != NULL) {
            lv_label_set_text(s_row_label[i], row->label);
        }
        if (s_row_value[i] == NULL) {
            continue;
        }
        char text[48];
        switch (row->type) {
            case CYD_ROW_STATUS:
                if (row->unit[0] != '\0') {
                    snprintf(text, sizeof(text), "%s %s", row->value, row->unit);
                } else {
                    snprintf(text, sizeof(text), "%s", row->value);
                }
                lv_label_set_text(s_row_value[i], text);
                lv_obj_set_style_text_color(s_row_value[i], lv_color_hex(tone_color(row->tone)), 0);
                break;
            case CYD_ROW_TOGGLE:
                lv_label_set_text(s_row_value[i], row->on ? "ON" : "OFF");
                if (s_row_pill[i] != NULL) {
                    lv_obj_set_style_bg_color(s_row_pill[i],
                                              lv_color_hex(row->on ? COL_OK : COL_BORDER), 0);
                }
                break;
            case CYD_ROW_STEPPER: {
                format_milli(row->value_m, text, sizeof(text));
                char with_unit[96];
                if (row->unit[0] != '\0') {
                    snprintf(with_unit, sizeof(with_unit), "%s %s", text, row->unit);
                } else {
                    snprintf(with_unit, sizeof(with_unit), "%s", text);
                }
                lv_label_set_text(s_row_value[i], with_unit);
                break;
            }
            default:
                break;
        }
    }
}

static void build_row(lv_obj_t *parent, int index, int y, int h) {
    const cyd_row_t *row = &s_view.rows[index];
    s_row_label[index] = NULL;
    s_row_value[index] = NULL;
    s_row_pill[index] = NULL;

    if (row->type == CYD_ROW_DIVIDER) {
        lv_obj_t *line = lv_obj_create(parent);
        lv_obj_remove_style_all(line);
        lv_obj_set_pos(line, 10, y + h / 2);
        lv_obj_set_size(line, BOARD_LCD_H_RES - 20, 1);
        lv_obj_set_style_bg_color(line, lv_color_hex(COL_BORDER), 0);
        lv_obj_set_style_bg_opa(line, LV_OPA_COVER, 0);
        lv_obj_clear_flag(line, LV_OBJ_FLAG_CLICKABLE);
        return;
    }

    lv_obj_t *panel = make_panel(parent, 6, y, BOARD_LCD_H_RES - 12, h);
    if (row->type == CYD_ROW_ACTION) {
        lv_obj_set_style_border_color(panel, lv_color_hex(COL_ACCENT), 0);
        lv_obj_set_style_bg_color(panel, lv_color_hex(0x10232a), 0);
    }
    if (row->type != CYD_ROW_STEPPER) {
        lv_obj_add_flag(panel, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(panel, (void *)(intptr_t)(index << 2));
        lv_obj_add_event_cb(panel, row_event_cb, LV_EVENT_CLICKED, NULL);
    }

    const lv_font_t *label_font = &lv_font_montserrat_14;
    const lv_font_t *value_font = h >= 32 ? &lv_font_montserrat_20 : &lv_font_montserrat_14;

    if (row->type == CYD_ROW_ACTION) {
        lv_obj_t *label = make_label(panel, row->label, value_font, COL_ACCENT);
        lv_obj_set_width(label, BOARD_LCD_H_RES - 32);
        lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);
        s_row_label[index] = label;
        return;
    }

    lv_obj_t *label = make_label(panel, row->label, label_font, COL_MUTED);
    lv_label_set_long_mode(label, LV_LABEL_LONG_DOT);
    lv_obj_set_width(label, row->type == CYD_ROW_STATUS || row->type == CYD_ROW_TOGGLE ? 150 : 120);
    lv_obj_set_pos(label, 10, 0);
    lv_obj_set_height(label, h);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_LEFT, 0);
    // Vertical centring of a one-line label inside the row.
    lv_obj_align(label, LV_ALIGN_LEFT_MID, 10, 0);
    s_row_label[index] = label;

    if (row->type == CYD_ROW_STATUS) {
        lv_obj_t *value = make_label(panel, "", value_font, COL_TEXT);
        lv_obj_set_width(value, 150);
        lv_label_set_long_mode(value, LV_LABEL_LONG_DOT);
        lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_RIGHT, 0);
        lv_obj_align(value, LV_ALIGN_RIGHT_MID, -10, 0);
        s_row_value[index] = value;
    } else if (row->type == CYD_ROW_TOGGLE) {
        lv_obj_t *pill = lv_obj_create(panel);
        lv_obj_remove_style_all(pill);
        lv_obj_set_size(pill, 46, h >= 32 ? 24 : 18);
        lv_obj_set_style_radius(pill, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(pill, LV_OPA_COVER, 0);
        lv_obj_clear_flag(pill, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(pill, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *text = make_label(pill, "OFF", &lv_font_montserrat_14, 0xffffff);
        lv_obj_center(text);
        lv_obj_align(pill, LV_ALIGN_RIGHT_MID, -10, 0);
        s_row_value[index] = text;
        s_row_pill[index] = pill;
        lv_obj_set_style_bg_color(pill, lv_color_hex(COL_BORDER), 0);
    } else if (row->type == CYD_ROW_STEPPER) {
        const int button = h >= 32 ? 26 : 18;
        lv_obj_t *minus = make_panel(panel, BOARD_LCD_H_RES - 12 - 10 - 2 * button - 60 - 4, 0, button, button);
        lv_obj_set_style_radius(minus, 4, 0);
        lv_obj_align(minus, LV_ALIGN_LEFT_MID, -8, 0);
        lv_obj_align(minus, LV_ALIGN_RIGHT_MID, -(10 + 60 + button + 4), 0);
        lv_obj_add_flag(minus, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(minus, (void *)(intptr_t)((index << 2) | CYD_PART_MINUS));
        lv_obj_add_event_cb(minus, row_event_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *minus_label = make_label(minus, "-", &lv_font_montserrat_20, COL_TEXT);
        lv_obj_center(minus_label);

        lv_obj_t *value = make_label(panel, "", value_font, COL_TEXT);
        lv_obj_set_width(value, 56);
        lv_obj_set_style_text_align(value, LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_align(value, LV_ALIGN_RIGHT_MID, -(10 + button + 4), 0);
        s_row_value[index] = value;

        lv_obj_t *plus = make_panel(panel, 0, 0, button, button);
        lv_obj_set_style_radius(plus, 4, 0);
        lv_obj_align(plus, LV_ALIGN_RIGHT_MID, -10, 0);
        lv_obj_add_flag(plus, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(plus, (void *)(intptr_t)((index << 2) | CYD_PART_PLUS));
        lv_obj_add_event_cb(plus, row_event_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_t *plus_label = make_label(plus, "+", &lv_font_montserrat_20, COL_TEXT);
        lv_obj_center(plus_label);
    }
}

static void build_screen(void) {
    lv_obj_t *old = s_screen;
    s_screen = lv_obj_create(NULL);
    lv_obj_set_style_bg_color(s_screen, lv_color_hex(COL_BG), 0);
    lv_obj_set_style_bg_opa(s_screen, LV_OPA_COVER, 0);
    lv_obj_clear_flag(s_screen, LV_OBJ_FLAG_SCROLLABLE);

    if (CYD_UI_TITLE_BAR) {
        lv_obj_t *title = make_label(s_screen,
                                     s_view.title[0] != '\0' ? s_view.title : "cyd4agents",
                                     &lv_font_montserrat_20, COL_TEXT);
        lv_obj_set_pos(title, 10, 5);

        lv_obj_t *rule = lv_obj_create(s_screen);
        lv_obj_remove_style_all(rule);
        lv_obj_set_pos(rule, 0, TITLE_H);
        lv_obj_set_size(rule, BOARD_LCD_H_RES, 2);
        lv_obj_set_style_bg_color(rule, lv_color_hex(COL_ACCENT), 0);
        lv_obj_set_style_bg_opa(rule, LV_OPA_COVER, 0);
        lv_obj_clear_flag(rule, LV_OBJ_FLAG_CLICKABLE);
    }

    const int count = s_view.row_count;
    int normal = 0;
    int dividers = 0;
    for (int i = 0; i < count; i++) {
        if (s_view.rows[i].type == CYD_ROW_DIVIDER) {
            dividers++;
        } else {
            normal++;
        }
    }
    const int divider_h = 8;
    int row_h = 44;
    if (normal > 0) {
        const int available = ROWS_H - (count - 1) * 4 - dividers * divider_h;
        row_h = available / normal;
        if (row_h > 44) row_h = 44;
        if (row_h < 18) row_h = 18;
    }
    int y = ROWS_TOP;
    for (int i = 0; i < count; i++) {
        const int h = s_view.rows[i].type == CYD_ROW_DIVIDER ? divider_h : row_h;
        build_row(s_screen, i, y, h);
        y += h + 4;
    }
    if (count == 0) {
        lv_obj_t *empty = make_label(s_screen, "No screen set", &lv_font_montserrat_14, COL_MUTED);
        lv_obj_set_pos(empty, 10, ROWS_TOP + 8);
    }

    lv_obj_t *strip = lv_obj_create(s_screen);
    lv_obj_remove_style_all(strip);
    lv_obj_set_pos(strip, 0, BOARD_LCD_V_RES - STRIP_H);
    lv_obj_set_size(strip, BOARD_LCD_H_RES, STRIP_H);
    lv_obj_set_style_bg_color(strip, lv_color_hex(0x111820), 0);
    lv_obj_set_style_bg_opa(strip, LV_OPA_COVER, 0);
    lv_obj_clear_flag(strip, LV_OBJ_FLAG_SCROLLABLE);

    s_strip_left = make_label(strip, "", &lv_font_montserrat_14, COL_MUTED);
    lv_obj_set_pos(s_strip_left, 8, 1);

    lv_obj_t *call = lv_obj_create(strip);
    lv_obj_remove_style_all(call);
    lv_obj_set_pos(call, BOARD_LCD_H_RES - 46, 2);
    lv_obj_set_size(call, 38, 14);
    lv_obj_set_style_radius(call, 3, 0);
    lv_obj_set_style_bg_color(call, lv_color_hex(0x152430), 0);
    lv_obj_set_style_bg_opa(call, LV_OPA_COVER, 0);
    lv_obj_add_flag(call, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(call, call_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *call_text = make_label(call, "CALL", &lv_font_montserrat_14, COL_ACCENT);
    lv_obj_center(call_text);

    s_strip_presence = make_label(strip, "", &lv_font_montserrat_14, COL_MUTED);
    lv_obj_set_width(s_strip_presence, 170);
    lv_label_set_long_mode(s_strip_presence, LV_LABEL_LONG_DOT);
    lv_obj_set_style_text_align(s_strip_presence, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(s_strip_presence, LV_ALIGN_RIGHT_MID, -52, 0);

    s_banner = NULL;
    s_modal = NULL;
    s_banner_sig[0] = '\0';
    s_modal_sig[0] = '\0';

    lv_screen_load(s_screen);
    if (old != NULL) {
        lv_obj_delete_async(old);
    }
    update_row_values();
}

static void update_strip(void) {
    if (s_strip_left == NULL) {
        return;
    }
    char text[64];
    snprintf(text, sizeof(text), "%s %s", s_status.wifi ? "wifi" : "offline",
             s_status.wifi ? s_status.ip : "");
    lv_label_set_text(s_strip_left, text);
    lv_obj_set_style_text_color(s_strip_left, lv_color_hex(s_status.wifi ? COL_OK : COL_ERR), 0);
    lv_obj_set_width(s_strip_left, 150);
    lv_label_set_long_mode(s_strip_left, LV_LABEL_LONG_DOT);

    char presence[80];
    int count = 0;
    if (cyd_presence_text(presence, sizeof(presence))) {
        lv_label_set_text(s_strip_presence, presence);
        lv_obj_set_style_text_color(s_strip_presence, lv_color_hex(COL_ACCENT), 0);
    } else {
        cyd_alert_t alerts[CYD_ALERTS_MAX];
        count = cyd_alerts_active(alerts, CYD_ALERTS_MAX);
        if (count > 0) {
            snprintf(presence, sizeof(presence), "! %d alert%s", count, count == 1 ? "" : "s");
            lv_label_set_text(s_strip_presence, presence);
            lv_obj_set_style_text_color(s_strip_presence, lv_color_hex(COL_WARN), 0);
        } else {
            snprintf(presence, sizeof(presence), "%dK heap", s_status.heap_kb);
            lv_label_set_text(s_strip_presence, presence);
            lv_obj_set_style_text_color(s_strip_presence, lv_color_hex(COL_MUTED), 0);
        }
    }
}

static void build_banner(void) {
    cyd_alert_t alerts[CYD_ALERTS_MAX];
    const int count = cyd_alerts_active(alerts, CYD_ALERTS_MAX);
    char sig[48];
    snprintf(sig, sizeof(sig), "%lu:%d", (unsigned long)(count > 0 ? alerts[0].id : 0), count);
    if (strcmp(sig, s_banner_sig) == 0) {
        return;
    }
    strncpy(s_banner_sig, sig, sizeof(s_banner_sig) - 1);
    if (s_banner != NULL) {
        lv_obj_delete(s_banner);
        s_banner = NULL;
    }
    if (count == 0) {
        return;
    }
    const cyd_alert_t *alert = &alerts[0];
    s_banner = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_banner);
    lv_obj_set_pos(s_banner, 4, 4);
    lv_obj_set_size(s_banner, BOARD_LCD_H_RES - 8, 44);
    lv_obj_set_style_radius(s_banner, 8, 0);
    lv_obj_set_style_bg_color(s_banner, lv_color_hex(tone_color(alert->tone)), 0);
    lv_obj_set_style_bg_opa(s_banner, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_banner, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_banner, banner_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(s_banner, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *title = make_label(s_banner, alert->title, &lv_font_montserrat_14, 0x08111a);
    lv_obj_set_pos(title, 10, 3);
    if (alert->body[0] != '\0') {
        lv_obj_t *body = make_label(s_banner, alert->body, &lv_font_montserrat_14, 0x08111a);
        lv_obj_set_pos(body, 10, 20);
        lv_obj_set_width(body, BOARD_LCD_H_RES - 36);
        lv_label_set_long_mode(body, LV_LABEL_LONG_DOT);
    }
    lv_obj_t *hint = make_label(s_banner, "tap to dismiss", &lv_font_montserrat_14, 0x08111a);
    lv_obj_align(hint, LV_ALIGN_RIGHT_MID, -8, 0);
}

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
        lv_obj_delete(s_modal);
        s_modal = NULL;
    }
    if (!active || prompt.answered || !prompt.active) {
        return;
    }

    s_modal = lv_obj_create(s_screen);
    lv_obj_remove_style_all(s_modal);
    lv_obj_set_pos(s_modal, 0, 0);
    lv_obj_set_size(s_modal, BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    lv_obj_set_style_bg_color(s_modal, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_modal, LV_OPA_70, 0);
    lv_obj_add_flag(s_modal, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_modal, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *card = lv_obj_create(s_modal);
    lv_obj_remove_style_all(card);
    lv_obj_set_pos(card, 10, 12);
    lv_obj_set_size(card, BOARD_LCD_H_RES - 20, BOARD_LCD_V_RES - 24);
    lv_obj_set_style_bg_color(card, lv_color_hex(COL_PANEL), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(card, 1, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(prompt.urgent ? COL_ERR : COL_ACCENT), 0);
    lv_obj_set_style_radius(card, 10, 0);
    lv_obj_clear_flag(card, LV_OBJ_FLAG_SCROLLABLE);

    char who[48];
    snprintf(who, sizeof(who), "%s asks:", prompt.agent);
    lv_obj_t *agent = make_label(card, who, &lv_font_montserrat_14, COL_ACCENT);
    lv_obj_set_pos(agent, 10, 6);

    lv_obj_t *question = make_label(card, prompt.question, &lv_font_montserrat_14, COL_TEXT);
    lv_obj_set_pos(question, 10, 24);
    lv_obj_set_width(question, BOARD_LCD_H_RES - 40);
    lv_obj_set_height(question, 44);
    lv_label_set_long_mode(question, LV_LABEL_LONG_WRAP);

    const int available = 188 - 74;
    int option_h = 28;
    if (prompt.option_count > 0) {
        option_h = (available - (prompt.option_count - 1) * 4) / prompt.option_count;
        if (option_h > 28) option_h = 28;
        if (option_h < 18) option_h = 18;
    }
    int y = 74;
    for (int i = 0; i < prompt.option_count; i++) {
        lv_obj_t *button = lv_obj_create(card);
        lv_obj_remove_style_all(button);
        lv_obj_set_pos(button, 10, y + i * (option_h + 4));
        lv_obj_set_size(button, BOARD_LCD_H_RES - 40, option_h);
        lv_obj_set_style_radius(button, 6, 0);
        lv_obj_set_style_bg_color(button, lv_color_hex(0x1b2733), 0);
        lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(button, 1, 0);
        lv_obj_set_style_border_color(button, lv_color_hex(tone_color(prompt.options[i].tone)), 0);
        lv_obj_add_flag(button, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_set_user_data(button, (void *)(intptr_t)i);
        lv_obj_add_event_cb(button, option_event_cb, LV_EVENT_CLICKED, NULL);
        lv_obj_clear_flag(button, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t *label = make_label(button, prompt.options[i].label, &lv_font_montserrat_14, COL_TEXT);
        lv_obj_align(label, LV_ALIGN_CENTER, 0, 0);
    }

    lv_obj_t *cancel = lv_obj_create(card);
    lv_obj_remove_style_all(cancel);
    lv_obj_set_pos(cancel, BOARD_LCD_H_RES - 20 - 10 - 70, BOARD_LCD_V_RES - 24 - 24);
    lv_obj_set_size(cancel, 70, 20);
    lv_obj_set_style_radius(cancel, 4, 0);
    lv_obj_set_style_bg_color(cancel, lv_color_hex(0x2a1a1a), 0);
    lv_obj_set_style_bg_opa(cancel, LV_OPA_COVER, 0);
    lv_obj_add_flag(cancel, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cancel, cancel_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_clear_flag(cancel, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *cancel_text = make_label(cancel, "Cancel", &lv_font_montserrat_14, COL_ERR);
    lv_obj_center(cancel_text);
}

static void do_sync(void) {
    const uint32_t gen = cyd_model_struct_gen();
    cyd_model_snapshot(&s_view);
    if (gen != s_struct_gen || s_screen == NULL) {
        s_struct_gen = gen;
        build_screen();
    } else {
        update_row_values();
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
    memset(s_row_pill, 0, sizeof(s_row_pill));
    s_screen = NULL;
    s_struct_gen = 0;
    cyd_ui_sync(false);
    ESP_LOGI(TAG, "renderer ready (%dx%d)", BOARD_LCD_H_RES, BOARD_LCD_V_RES);
}
