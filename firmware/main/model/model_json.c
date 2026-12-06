#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "model.h"

#define SCREEN_JSON_MAX 3072

static void set_error(char *err, size_t cap, const char *fmt, ...) {
    if (err == NULL || cap == 0) {
        return;
    }
    va_list args;
    va_start(args, fmt);
    vsnprintf(err, cap, fmt, args);
    va_end(args);
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (cap == 0) {
        return;
    }
    strncpy(dst, src, cap - 1);
    dst[cap - 1] = '\0';
}

// Reads a string through a generous scratch buffer so over-long values are rejected rather than
// silently truncated (the limit is part of the contract, §5 of the plan).
static bool read_string(cyd_json_t *json, char *out, size_t cap, char *err, size_t err_cap,
                        const char *field) {
    char scratch[128];
    if (!cyd_json_string(json, scratch, sizeof(scratch))) {
        set_error(err, err_cap, "%s must be a string", field);
        return false;
    }
    if (strlen(scratch) >= cap) {
        set_error(err, err_cap, "%s is too long (max %u)", field, (unsigned)(cap - 1));
        return false;
    }
    copy_str(out, cap, scratch);
    return true;
}

static bool is_slug(const char *text) {
    if (text[0] == '\0') {
        return false;
    }
    const char first = text[0];
    if (!((first >= 'a' && first <= 'z') || (first >= '0' && first <= '9'))) {
        return false;
    }
    for (const char *p = text + 1; *p != '\0'; p++) {
        if (!((*p >= 'a' && *p <= 'z') || (*p >= '0' && *p <= '9') || *p == '-')) {
            return false;
        }
    }
    return true;
}

static bool read_milli(cyd_json_t *json, int32_t *out, char *err, size_t err_cap,
                       const char *field) {
    if (cyd_json_peek(json) == '"') {
        char text[32];
        if (!cyd_json_string(json, text, sizeof(text))) {
            set_error(err, err_cap, "%s must be a number", field);
            return false;
        }
        char *end = NULL;
        const double value = strtod(text, &end);
        if (end == text || *end != '\0') {
            set_error(err, err_cap, "%s must be a number", field);
            return false;
        }
        *out = (int32_t)(value * 1000.0 + (value < 0 ? -0.5 : 0.5));
        return true;
    }
    double value = 0;
    if (!cyd_json_number(json, &value)) {
        set_error(err, err_cap, "%s must be a number", field);
        return false;
    }
    *out = (int32_t)(value * 1000.0 + (value < 0 ? -0.5 : 0.5));
    return true;
}

static bool parse_action(cyd_json_t *json, cyd_action_t *action, char *err, size_t err_cap) {
    if (!cyd_json_eat(json, '{')) {
        set_error(err, err_cap, "action must be an object");
        return false;
    }
    if (cyd_json_eat(json, '}')) {
        return true;
    }
    do {
        char name[24];
        if (!cyd_json_member(json, name, sizeof(name))) {
            set_error(err, err_cap, "action member must be a name");
            return false;
        }
        if (strcmp(name, "kind") == 0) {
            char kind[16];
            if (!read_string(json, kind, sizeof(kind), err, err_cap, "action.kind")) return false;
            if (strcmp(kind, "ha") == 0) {
                action->kind = CYD_ACTION_HA;
            } else if (strcmp(kind, "ha_scene") == 0) {
                action->kind = CYD_ACTION_HA_SCENE;
                if (action->domain[0] == '\0') copy_str(action->domain, sizeof(action->domain), "scene");
                if (action->service[0] == '\0') copy_str(action->service, sizeof(action->service), "turn_on");
            } else if (strcmp(kind, "event") == 0) {
                action->kind = CYD_ACTION_EVENT;
            } else if (strcmp(kind, "none") == 0) {
                action->kind = CYD_ACTION_NONE;
            } else {
                set_error(err, err_cap, "unknown action.kind \"%s\"", kind);
                return false;
            }
        } else if (strcmp(name, "domain") == 0) {
            if (!read_string(json, action->domain, sizeof(action->domain), err, err_cap,
                             "action.domain")) return false;
        } else if (strcmp(name, "service") == 0) {
            if (!read_string(json, action->service, sizeof(action->service), err, err_cap,
                             "action.service")) return false;
        } else if (strcmp(name, "entity") == 0) {
            if (!read_string(json, action->entity, sizeof(action->entity), err, err_cap,
                             "action.entity")) return false;
        } else if (strcmp(name, "event") == 0) {
            if (!read_string(json, action->event, sizeof(action->event), err, err_cap,
                             "action.event")) return false;
        } else if (strcmp(name, "data") == 0) {
            if (cyd_json_peek(json) == '{') {
                if (!cyd_json_skip(json)) {
                    set_error(err, err_cap, "action.data must be valid JSON");
                    return false;
                }
            } else if (!read_string(json, action->data, sizeof(action->data), err, err_cap,
                                    "action.data")) {
                return false;
            }
        } else {
            set_error(err, err_cap, "unknown field \"action.%s\"", name);
            return false;
        }
    } while (cyd_json_eat(json, ','));
    if (!cyd_json_eat(json, '}')) {
        set_error(err, err_cap, "unterminated action object");
        return false;
    }
    return true;
}

static bool parse_row(cyd_json_t *json, cyd_row_t *row, int index, char *err, size_t err_cap) {
    memset(row, 0, sizeof(*row));
    row->step_m = 1000;
    row->min_m = 0;
    row->max_m = 100000;
    row->type = (cyd_row_type_t)-1;
    if (!cyd_json_eat(json, '{')) {
        set_error(err, err_cap, "each row must be an object");
        return false;
    }
    if (cyd_json_eat(json, '}')) {
        set_error(err, err_cap, "row is empty");
        return false;
    }
    do {
        char name[24];
        if (!cyd_json_member(json, name, sizeof(name))) {
            set_error(err, err_cap, "row member must be a name");
            return false;
        }
        if (strcmp(name, "id") == 0) {
            if (!read_string(json, row->id, sizeof(row->id), err, err_cap, "id")) return false;
        } else if (strcmp(name, "type") == 0) {
            char type[16];
            if (!read_string(json, type, sizeof(type), err, err_cap, "type")) return false;
            if (strcmp(type, "status") == 0) {
                row->type = CYD_ROW_STATUS;
            } else if (strcmp(type, "action") == 0) {
                row->type = CYD_ROW_ACTION;
            } else if (strcmp(type, "toggle") == 0) {
                row->type = CYD_ROW_TOGGLE;
            } else if (strcmp(type, "stepper") == 0) {
                row->type = CYD_ROW_STEPPER;
            } else if (strcmp(type, "divider") == 0) {
                row->type = CYD_ROW_DIVIDER;
            } else {
                set_error(err, err_cap, "unknown row type \"%s\"", type);
                return false;
            }
        } else if (strcmp(name, "label") == 0) {
            if (!read_string(json, row->label, sizeof(row->label), err, err_cap, "label")) return false;
        } else if (strcmp(name, "value") == 0) {
            if (cyd_json_peek(json) == '"') {
                if (!read_string(json, row->value, sizeof(row->value), err, err_cap, "value")) {
                    return false;
                }
                char *end = NULL;
                const double number = strtod(row->value, &end);
                if (end != row->value && *end == '\0') {
                    row->value_m = (int32_t)(number * 1000.0 + (number < 0 ? -0.5 : 0.5));
                }
            } else if (!read_milli(json, &row->value_m, err, err_cap, "value")) {
                return false;
            }
        } else if (strcmp(name, "unit") == 0) {
            if (!read_string(json, row->unit, sizeof(row->unit), err, err_cap, "unit")) return false;
        } else if (strcmp(name, "tone") == 0) {
            char tone[12];
            if (!read_string(json, tone, sizeof(tone), err, err_cap, "tone")) return false;
            row->tone = cyd_tone_parse(tone);
            if (row->tone == CYD_TONE_DEFAULT && strcmp(tone, "default") != 0) {
                set_error(err, err_cap, "unknown tone \"%s\"", tone);
                return false;
            }
        } else if (strcmp(name, "entity") == 0) {
            if (!read_string(json, row->entity, sizeof(row->entity), err, err_cap, "entity")) return false;
        } else if (strcmp(name, "attr") == 0) {
            if (!read_string(json, row->attr, sizeof(row->attr), err, err_cap, "attr")) return false;
        } else if (strcmp(name, "on") == 0) {
            if (!cyd_json_bool(json, &row->on)) {
                set_error(err, err_cap, "on must be true or false");
                return false;
            }
        } else if (strcmp(name, "min") == 0) {
            if (!read_milli(json, &row->min_m, err, err_cap, "min")) return false;
        } else if (strcmp(name, "max") == 0) {
            if (!read_milli(json, &row->max_m, err, err_cap, "max")) return false;
        } else if (strcmp(name, "step") == 0) {
            if (!read_milli(json, &row->step_m, err, err_cap, "step")) return false;
        } else if (strcmp(name, "service") == 0) {
            if (!read_string(json, row->service, sizeof(row->service), err, err_cap,
                             "service")) return false;
        } else if (strcmp(name, "field") == 0) {
            if (!read_string(json, row->field, sizeof(row->field), err, err_cap, "field")) return false;
        } else if (strcmp(name, "action") == 0) {
            if (!parse_action(json, &row->action, err, err_cap)) return false;
        } else {
            set_error(err, err_cap, "unknown field \"%s\"", name);
            return false;
        }
    } while (cyd_json_eat(json, ','));
    if (!cyd_json_eat(json, '}')) {
        set_error(err, err_cap, "unterminated row object");
        return false;
    }

    // Values are accepted in any member order; validation happens once the type is known.
    if ((int)row->type < 0) {
        set_error(err, err_cap, "row \"%s\" is missing type", row->id);
        return false;
    }
    if (row->type != CYD_ROW_DIVIDER && row->label[0] == '\0') {
        set_error(err, err_cap, "row \"%s\" is missing label", row->id);
        return false;
    }
    if (row->id[0] == '\0') {
        if (row->type == CYD_ROW_DIVIDER) {
            // Dividers carry no id in the contract; give them a private one for lookup/logging.
            snprintf(row->id, sizeof(row->id), "divider-%d", index);
        } else {
            set_error(err, err_cap, "row is missing id");
            return false;
        }
    }
    if (!is_slug(row->id)) {
        set_error(err, err_cap, "id \"%s\" must be lowercase [a-z0-9-]", row->id);
        return false;
    }
    if (row->type == CYD_ROW_ACTION && row->action.kind == CYD_ACTION_NONE) {
        set_error(err, err_cap, "action row \"%s\" needs an action", row->id);
        return false;
    }
    if (row->type == CYD_ROW_TOGGLE && row->entity[0] == '\0') {
        set_error(err, err_cap, "toggle row \"%s\" needs an entity", row->id);
        return false;
    }
    if (row->type == CYD_ROW_STEPPER) {
        if (row->entity[0] == '\0' || row->service[0] == '\0' || row->field[0] == '\0') {
            set_error(err, err_cap, "stepper row \"%s\" needs entity, service and field", row->id);
            return false;
        }
        if (row->step_m <= 0 || row->max_m <= row->min_m) {
            set_error(err, err_cap, "stepper row \"%s\" has an invalid range", row->id);
            return false;
        }
    }
    if (row->type == CYD_ROW_ACTION && row->action.kind == CYD_ACTION_EVENT &&
        row->action.event[0] == '\0') {
        set_error(err, err_cap, "event action \"%s\" needs an event name", row->id);
        return false;
    }
    return true;
}

esp_err_t cyd_model_parse_json(const char *json, size_t len, cyd_screen_t *out, char *err,
                               size_t err_cap) {
    if (err != NULL && err_cap > 0) {
        err[0] = '\0';
    }
    if (len == 0 || len > SCREEN_JSON_MAX) {
        set_error(err, err_cap, "screen document must be 1..%d bytes", SCREEN_JSON_MAX);
        return ESP_ERR_INVALID_SIZE;
    }
    memset(out, 0, sizeof(*out));
    cyd_json_t cursor;
    cyd_json_init(&cursor, json, len);
    if (!cyd_json_eat(&cursor, '{')) {
        set_error(err, err_cap, "screen must be a JSON object");
        return ESP_ERR_INVALID_ARG;
    }
    if (cyd_json_eat(&cursor, '}')) {
        set_error(err, err_cap, "screen is empty");
        return ESP_ERR_INVALID_ARG;
    }
    bool have_rows = false;
    do {
        char name[24];
        if (!cyd_json_member(&cursor, name, sizeof(name))) {
            set_error(err, err_cap, "screen member must be a name");
            return ESP_ERR_INVALID_ARG;
        }
        if (strcmp(name, "rev") == 0) {
            long ignored = 0;
            if (!cyd_json_int(&cursor, &ignored)) {
                set_error(err, err_cap, "rev must be an integer");
                return ESP_ERR_INVALID_ARG;
            }
        } else if (strcmp(name, "title") == 0) {
            if (!read_string(&cursor, out->title, sizeof(out->title), err, err_cap, "title")) {
                return ESP_ERR_INVALID_ARG;
            }
        } else if (strcmp(name, "theme") == 0) {
            char theme[12];
            if (!read_string(&cursor, theme, sizeof(theme), err, err_cap, "theme")) {
                return ESP_ERR_INVALID_ARG;
            }
            out->theme = cyd_theme_parse(theme);
            if (out->theme == CYD_THEME_SLATE && strcmp(theme, "slate") != 0) {
                set_error(err, err_cap, "unknown theme \"%s\"", theme);
                return ESP_ERR_INVALID_ARG;
            }
        } else if (strcmp(name, "rows") == 0) {
            if (!cyd_json_eat(&cursor, '[')) {
                set_error(err, err_cap, "rows must be an array");
                return ESP_ERR_INVALID_ARG;
            }
            have_rows = true;
            if (!cyd_json_eat(&cursor, ']')) {
                do {
                    if (out->row_count >= CYD_MAX_ROWS) {
                        set_error(err, err_cap, "at most %d rows are allowed", CYD_MAX_ROWS);
                        return ESP_ERR_INVALID_ARG;
                    }
                    if (!parse_row(&cursor, &out->rows[out->row_count], out->row_count, err, err_cap)) {
                        return ESP_ERR_INVALID_ARG;
                    }
                    for (int i = 0; i < out->row_count; i++) {
                        if (strcmp(out->rows[i].id, out->rows[out->row_count].id) == 0) {
                            set_error(err, err_cap, "duplicate row id \"%s\"",
                                      out->rows[out->row_count].id);
                            return ESP_ERR_INVALID_ARG;
                        }
                    }
                    out->row_count++;
                } while (cyd_json_eat(&cursor, ','));
                if (!cyd_json_eat(&cursor, ']')) {
                    set_error(err, err_cap, "unterminated rows array");
                    return ESP_ERR_INVALID_ARG;
                }
            }
        } else {
            set_error(err, err_cap, "unknown field \"%s\"", name);
            return ESP_ERR_INVALID_ARG;
        }
    } while (cyd_json_eat(&cursor, ','));
    if (!cyd_json_eat(&cursor, '}')) {
        set_error(err, err_cap, "unterminated screen object");
        return ESP_ERR_INVALID_ARG;
    }
    if (cyd_json_peek(&cursor) != '\0') {
        set_error(err, err_cap, "trailing data after the screen object");
        return ESP_ERR_INVALID_ARG;
    }
    if (!have_rows) {
        set_error(err, err_cap, "screen is missing rows");
        return ESP_ERR_INVALID_ARG;
    }
    return ESP_OK;
}

typedef struct {
    char *buf;
    size_t cap;
    size_t len;
    bool ok;
} writer_t;

static void w_raw(writer_t *w, const char *text) {
    if (!w->ok) {
        return;
    }
    const size_t n = strlen(text);
    if (w->len + n + 1 > w->cap) {
        w->ok = false;
        return;
    }
    memcpy(w->buf + w->len, text, n);
    w->len += n;
    w->buf[w->len] = '\0';
}

static void w_string(writer_t *w, const char *text) {
    w_raw(w, "\"");
    for (const char *p = text; *p != '\0' && w->ok; p++) {
        char escaped[8];
        const unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            escaped[0] = '\\';
            escaped[1] = (char)c;
            escaped[2] = '\0';
        } else if (c < 0x20) {
            snprintf(escaped, sizeof(escaped), "\\u%04x", c);
        } else {
            escaped[0] = (char)c;
            escaped[1] = '\0';
        }
        w_raw(w, escaped);
    }
    w_raw(w, "\"");
}

static void w_milli(writer_t *w, int32_t milli) {
    char text[32];
    const int32_t abs_value = milli < 0 ? -milli : milli;
    const int32_t whole = abs_value / 1000;
    int32_t fraction = abs_value % 1000;
    char frac[4] = "";
    if (fraction != 0) {
        // Trim trailing zeros: 21.500 -> 21.5, 0.250 -> 0.25.
        frac[0] = (char)('0' + (fraction / 100));
        frac[1] = (char)('0' + ((fraction / 10) % 10));
        frac[2] = (char)('0' + (fraction % 10));
        frac[3] = '\0';
        for (int i = 2; i >= 0 && frac[i] == '0'; i--) {
            frac[i] = '\0';
        }
    }
    snprintf(text, sizeof(text), "%s%ld%s%s", milli < 0 ? "-" : "", (long)whole,
             frac[0] != '\0' ? "." : "", frac);
    w_raw(w, text);
}

static const char *type_name(cyd_row_type_t type) {
    switch (type) {
        case CYD_ROW_ACTION: return "action";
        case CYD_ROW_TOGGLE: return "toggle";
        case CYD_ROW_STEPPER: return "stepper";
        case CYD_ROW_DIVIDER: return "divider";
        case CYD_ROW_STATUS:
        default: return "status";
    }
}

static void write_action(writer_t *w, const cyd_action_t *action) {
    w_raw(w, "{\"kind\":");
    switch (action->kind) {
        case CYD_ACTION_HA: w_string(w, "ha"); break;
        case CYD_ACTION_HA_SCENE: w_string(w, "ha_scene"); break;
        case CYD_ACTION_EVENT: w_string(w, "event"); break;
        default: w_string(w, "none"); break;
    }
    if (action->domain[0] != '\0') {
        w_raw(w, ",\"domain\":"); w_string(w, action->domain);
    }
    if (action->service[0] != '\0') {
        w_raw(w, ",\"service\":"); w_string(w, action->service);
    }
    if (action->entity[0] != '\0') {
        w_raw(w, ",\"entity\":"); w_string(w, action->entity);
    }
    if (action->event[0] != '\0') {
        w_raw(w, ",\"event\":"); w_string(w, action->event);
    }
    if (action->data[0] != '\0') {
        w_raw(w, ",\"data\":"); w_string(w, action->data);
    }
    w_raw(w, "}");
}

bool cyd_model_write_json(const cyd_screen_t *screen, char *out, size_t cap) {
    writer_t w = {.buf = out, .cap = cap, .len = 0, .ok = true};
    if (cap > 0) out[0] = '\0';
    char text[32];
    snprintf(text, sizeof(text), "{\"rev\":%lu,\"title\":", (unsigned long)screen->rev);
    w_raw(&w, text);
    w_string(&w, screen->title);
    w_raw(&w, ",\"theme\":");
    w_string(&w, cyd_theme_name(screen->theme));
    w_raw(&w, ",\"rows\":[");
    for (int i = 0; i < screen->row_count; i++) {
        const cyd_row_t *row = &screen->rows[i];
        if (i > 0) w_raw(&w, ",");
        w_raw(&w, "{");
        if (row->type != CYD_ROW_DIVIDER) {
            w_raw(&w, "\"id\":"); w_string(&w, row->id);
            w_raw(&w, ",");
        }
        w_raw(&w, "\"type\":"); w_string(&w, type_name(row->type));
        if (row->label[0] != '\0') {
            w_raw(&w, ",\"label\":"); w_string(&w, row->label);
        }
        switch (row->type) {
            case CYD_ROW_STATUS:
                w_raw(&w, ",\"value\":"); w_string(&w, row->value);
                if (row->unit[0] != '\0') { w_raw(&w, ",\"unit\":"); w_string(&w, row->unit); }
                if (row->tone != CYD_TONE_DEFAULT) { w_raw(&w, ",\"tone\":"); w_string(&w, cyd_tone_name(row->tone)); }
                break;
            case CYD_ROW_TOGGLE:
                w_raw(&w, row->on ? ",\"on\":true" : ",\"on\":false");
                w_raw(&w, ",\"entity\":"); w_string(&w, row->entity);
                if (row->service[0] != '\0') { w_raw(&w, ",\"service\":"); w_string(&w, row->service); }
                break;
            case CYD_ROW_STEPPER:
                w_raw(&w, ",\"value\":"); w_milli(&w, row->value_m);
                w_raw(&w, ",\"min\":"); w_milli(&w, row->min_m);
                w_raw(&w, ",\"max\":"); w_milli(&w, row->max_m);
                w_raw(&w, ",\"step\":"); w_milli(&w, row->step_m);
                if (row->unit[0] != '\0') { w_raw(&w, ",\"unit\":"); w_string(&w, row->unit); }
                w_raw(&w, ",\"entity\":"); w_string(&w, row->entity);
                w_raw(&w, ",\"service\":"); w_string(&w, row->service);
                w_raw(&w, ",\"field\":"); w_string(&w, row->field);
                break;
            case CYD_ROW_ACTION:
                w_raw(&w, ",\"action\":"); write_action(&w, &row->action);
                break;
            case CYD_ROW_DIVIDER:
            default:
                break;
        }
        w_raw(&w, "}");
    }
    w_raw(&w, "]}");
    return w.ok;
}
