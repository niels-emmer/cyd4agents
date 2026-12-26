#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"
#include "entity.h"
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

// The theme name is part of the contract ("slate" | "paper" | "contrast"); an unknown name is
// rejected rather than defaulted, in screen_set and screen_edit alike.
static bool read_theme(cyd_json_t *json, cyd_theme_t *out, char *err, size_t err_cap) {
    char name[12];
    if (!read_string(json, name, sizeof(name), err, err_cap, "theme")) {
        return false;
    }
    *out = cyd_theme_parse(name);
    if (*out == CYD_THEME_SLATE && strcmp(name, "slate") != 0) {
        set_error(err, err_cap, "unknown theme \"%s\"", name);
        return false;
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

// Reads a `ts` epoch as a plain unsigned 32-bit integer. The generic cyd_json_int() saturates at
// 2,147,483,647, which would silently accept an out-of-range value as 2038; this rejects anything
// that is not digits or exceeds UINT32_MAX.
static bool read_ts(cyd_json_t *json, uint32_t *out, char *err, size_t err_cap) {
    const char *raw = NULL;
    size_t span = 0;
    if (!cyd_json_raw(json, &raw, &span) || span == 0) {
        set_error(err, err_cap, "ts must be a non-negative 32-bit integer");
        return false;
    }
    uint64_t value = 0;
    for (size_t i = 0; i < span; i++) {
        if (raw[i] < '0' || raw[i] > '9') {
            set_error(err, err_cap, "ts must be a non-negative 32-bit integer");
            return false;
        }
        const uint64_t digit = (uint64_t)(raw[i] - '0');
        if (value > ((uint64_t)UINT32_MAX - digit) / 10u) {
            set_error(err, err_cap, "ts must be a non-negative 32-bit integer");
            return false;
        }
        value = value * 10u + digit;
    }
    *out = (uint32_t)value;
    return true;
}

static bool parse_action(cyd_json_t *json, cyd_action_t *action, bool *data_object, char *err,
                         size_t err_cap) {
    if (data_object != NULL) *data_object = false;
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
            } else if (strcmp(kind, "ha_event") == 0) {
                action->kind = CYD_ACTION_HA_EVENT;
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
                if (data_object != NULL) *data_object = true;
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

static bool is_entity_chars(const char *text) {
    if (text[0] == '\0') {
        return false;
    }
    for (const char *p = text; *p != '\0'; p++) {
        const char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.') continue;
        return false;
    }
    return true;
}

static bool is_attr_chars(const char *text) {
    if (text[0] == '\0') {
        return false;
    }
    for (const char *p = text; *p != '\0'; p++) {
        const char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') continue;
        return false;
    }
    return true;
}

static bool entity_in_domain(const char *entity, const char *domain) {
    const size_t len = strlen(domain);
    return strncmp(entity, domain, len) == 0 && entity[len] == '.';
}

// Item-level presence flags, so scene_bar can reject multi_status-only fields (and vice versa)
// without depending on JSON member order.
#define ITEM_HAS_VALUE 0x01u
#define ITEM_HAS_UNIT 0x02u
#define ITEM_HAS_ENTITY 0x04u
#define ITEM_HAS_ATTR 0x08u
#define ITEM_HAS_TONE 0x10u

// Accepts a string or a number; numbers keep their source text (no float formatting).
static bool read_text_value(cyd_json_t *json, char *out, size_t cap, char *err, size_t err_cap,
                            const char *field) {
    if (cyd_json_peek(json) == '"') {
        return read_string(json, out, cap, err, err_cap, field);
    }
    if (cyd_json_peek(json) == '{' || cyd_json_peek(json) == '[') {
        set_error(err, err_cap, "%s must be a string or number", field);
        return false;
    }
    const char *raw = NULL;
    size_t span = 0;
    if (!cyd_json_raw(json, &raw, &span) || span == 0) {
        set_error(err, err_cap, "%s must be a string or number", field);
        return false;
    }
    if (span >= cap) {
        set_error(err, err_cap, "%s is too long (max %u)", field, (unsigned)(cap - 1));
        return false;
    }
    memcpy(out, raw, span);
    out[span] = '\0';
    return true;
}

static bool parse_item(cyd_json_t *json, cyd_multi_item_t *item, uint8_t *flags, char *err,
                       size_t err_cap) {
    memset(item, 0, sizeof(*item));
    *flags = 0;
    if (!cyd_json_eat(json, '{')) {
        set_error(err, err_cap, "each item must be an object");
        return false;
    }
    if (cyd_json_eat(json, '}')) {
        set_error(err, err_cap, "item is empty");
        return false;
    }
    do {
        char name[24];
        if (!cyd_json_member(json, name, sizeof(name))) {
            set_error(err, err_cap, "item member must be a name");
            return false;
        }
        if (strcmp(name, "label") == 0) {
            if (!read_string(json, item->label, sizeof(item->label), err, err_cap, "item.label")) {
                return false;
            }
        } else if (strcmp(name, "value") == 0) {
            if (!read_text_value(json, item->value, sizeof(item->value), err, err_cap,
                                 "item.value")) {
                return false;
            }
            *flags |= ITEM_HAS_VALUE;
        } else if (strcmp(name, "unit") == 0) {
            if (!read_string(json, item->unit, sizeof(item->unit), err, err_cap, "item.unit")) {
                return false;
            }
            *flags |= ITEM_HAS_UNIT;
        } else if (strcmp(name, "entity") == 0) {
            if (!read_string(json, item->entity, sizeof(item->entity), err, err_cap,
                             "item.entity")) {
                return false;
            }
            *flags |= ITEM_HAS_ENTITY;
        } else if (strcmp(name, "attr") == 0) {
            if (!read_string(json, item->attr, sizeof(item->attr), err, err_cap, "item.attr")) {
                return false;
            }
            *flags |= ITEM_HAS_ATTR;
        } else if (strcmp(name, "tone") == 0) {
            char tone[12];
            if (!read_string(json, tone, sizeof(tone), err, err_cap, "item.tone")) return false;
            item->tone = cyd_tone_parse(tone);
            if (item->tone == CYD_TONE_DEFAULT && strcmp(tone, "default") != 0) {
                set_error(err, err_cap, "unknown item tone \"%s\"", tone);
                return false;
            }
            *flags |= ITEM_HAS_TONE;
        } else {
            set_error(err, err_cap, "unknown field \"item.%s\"", name);
            return false;
        }
    } while (cyd_json_eat(json, ','));
    if (!cyd_json_eat(json, '}')) {
        set_error(err, err_cap, "unterminated item object");
        return false;
    }
    if (item->label[0] == '\0') {
        set_error(err, err_cap, "each item needs a label");
        return false;
    }
    if (item->entity[0] != '\0' && !is_entity_chars(item->entity)) {
        set_error(err, err_cap, "item entity \"%s\" must be [a-z0-9_.]+", item->entity);
        return false;
    }
    if (item->attr[0] != '\0' && !is_attr_chars(item->attr)) {
        set_error(err, err_cap, "item attr \"%s\" must be [a-z0-9_]+", item->attr);
        return false;
    }
    return true;
}

static bool parse_items(cyd_json_t *json, cyd_multi_item_t *items, uint8_t *flags, int *count,
                        char *err, size_t err_cap) {
    if (!cyd_json_eat(json, '[')) {
        set_error(err, err_cap, "items must be an array");
        return false;
    }
    *count = 0;
    if (cyd_json_eat(json, ']')) {
        set_error(err, err_cap, "items must not be empty");
        return false;
    }
    do {
        if (*count >= CYD_SCENE_ITEMS_MAX) {
            set_error(err, err_cap, "at most %d items are allowed", CYD_SCENE_ITEMS_MAX);
            return false;
        }
        if (!parse_item(json, &items[*count], &flags[*count], err, err_cap)) {
            return false;
        }
        (*count)++;
    } while (cyd_json_eat(json, ','));
    if (!cyd_json_eat(json, ']')) {
        set_error(err, err_cap, "unterminated items array");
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
    cyd_multi_item_t item_buf[CYD_SCENE_ITEMS_MAX];
    uint8_t item_flags[CYD_SCENE_ITEMS_MAX];
    int item_count = 0;
    bool has_items = false;
    bool has_action = false;
    bool has_on = false;
    bool has_service = false;
    bool has_field = false;
    bool has_value = false;
    bool has_unit = false;
    bool has_min = false;
    bool has_max = false;
    bool has_step = false;
    bool has_current_value = false;
    bool has_current_unit = false;
    bool has_target_value = false;
    bool has_sender = false;
    bool has_text = false;
    bool has_ts = false;
    bool has_domain = false;
    bool has_options = false;
    bool has_seconds = false;
    bool has_tone = false;
    bool has_show_date = false;
    bool action_data_object = false;
    long seconds = 0;
    char entity_domain[24] = "";
    char option_buf[CYD_ENTITY_OPTIONS_MAX][CYD_OPTION_LEN];
    int option_count = 0;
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
            } else if (strcmp(type, "climate") == 0) {
                row->type = CYD_ROW_CLIMATE;
            } else if (strcmp(type, "multi_status") == 0) {
                row->type = CYD_ROW_MULTI_STATUS;
            } else if (strcmp(type, "scene_bar") == 0) {
                row->type = CYD_ROW_SCENE_BAR;
            } else if (strcmp(type, "message") == 0) {
                row->type = CYD_ROW_MESSAGE;
            } else if (strcmp(type, "entity") == 0) {
                row->type = CYD_ROW_ENTITY;
            } else if (strcmp(type, "timer") == 0) {
                row->type = CYD_ROW_TIMER;
            } else if (strcmp(type, "clock") == 0) {
                row->type = CYD_ROW_CLOCK;
            } else {
                set_error(err, err_cap, "unknown row type \"%s\"", type);
                return false;
            }
        } else if (strcmp(name, "label") == 0) {
            if (!read_string(json, row->label, sizeof(row->label), err, err_cap, "label")) return false;
        } else if (strcmp(name, "value") == 0) {
            has_value = true;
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
            has_unit = true;
            if (!read_string(json, row->unit, sizeof(row->unit), err, err_cap, "unit")) return false;
        } else if (strcmp(name, "tone") == 0) {
            has_tone = true;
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
            has_on = true;
            if (!cyd_json_bool(json, &row->on)) {
                set_error(err, err_cap, "on must be true or false");
                return false;
            }
        } else if (strcmp(name, "min") == 0) {
            has_min = true;
            if (!read_milli(json, &row->min_m, err, err_cap, "min")) return false;
        } else if (strcmp(name, "max") == 0) {
            has_max = true;
            if (!read_milli(json, &row->max_m, err, err_cap, "max")) return false;
        } else if (strcmp(name, "step") == 0) {
            has_step = true;
            if (!read_milli(json, &row->step_m, err, err_cap, "step")) return false;
        } else if (strcmp(name, "service") == 0) {
            has_service = true;
            if (!read_string(json, row->service, sizeof(row->service), err, err_cap,
                             "service")) return false;
        } else if (strcmp(name, "field") == 0) {
            has_field = true;
            if (!read_string(json, row->field, sizeof(row->field), err, err_cap, "field")) return false;
        } else if (strcmp(name, "action") == 0) {
            has_action = true;
            if (!parse_action(json, &row->action, &action_data_object, err, err_cap)) return false;
        } else if (strcmp(name, "items") == 0) {
            has_items = true;
            if (!parse_items(json, item_buf, item_flags, &item_count, err, err_cap)) return false;
        } else if (strcmp(name, "current_value") == 0) {
            has_current_value = true;
            if (!read_milli(json, &row->climate.current_value_m, err, err_cap, "current_value")) {
                return false;
            }
        } else if (strcmp(name, "current_unit") == 0) {
            has_current_unit = true;
            if (!read_string(json, row->climate.current_unit, sizeof(row->climate.current_unit),
                             err, err_cap, "current_unit")) {
                return false;
            }
        } else if (strcmp(name, "target_value") == 0) {
            has_target_value = true;
            if (!read_milli(json, &row->climate.target_value_m, err, err_cap, "target_value")) {
                return false;
            }
        } else if (strcmp(name, "sender") == 0) {
            has_sender = true;
            if (!read_string(json, row->message.sender, sizeof(row->message.sender), err, err_cap,
                             "sender")) {
                return false;
            }
        } else if (strcmp(name, "text") == 0) {
            has_text = true;
            if (!read_string(json, row->message.text, sizeof(row->message.text), err, err_cap,
                             "text")) {
                return false;
            }
        } else if (strcmp(name, "ts") == 0) {
            // Device-owned metadata (written by screen_get); accepted so a cached or round-tripped
            // document parses unchanged. The model re-stamps changed content when the clock is set.
            has_ts = true;
            if (!read_ts(json, &row->message.ts, err, err_cap)) {
                return false;
            }
        } else if (strcmp(name, "domain") == 0) {
            has_domain = true;
            if (!read_string(json, entity_domain, sizeof(entity_domain), err, err_cap, "domain")) {
                return false;
            }
        } else if (strcmp(name, "showDate") == 0) {
            has_show_date = true;
            if (!cyd_json_bool(json, &row->clock.show_date)) {
                set_error(err, err_cap, "showDate must be true or false");
                return false;
            }
        } else if (strcmp(name, "seconds") == 0) {
            has_seconds = true;
            if (!cyd_json_int(json, &seconds)) {
                set_error(err, err_cap, "seconds must be an integer");
                return false;
            }
            if (seconds < 1 || seconds > (long)CYD_TIMER_MAX_SECONDS) {
                set_error(err, err_cap, "seconds must be 1..%u", (unsigned)CYD_TIMER_MAX_SECONDS);
                return false;
            }
            row->timer.seconds = (uint32_t)seconds;
        } else if (strcmp(name, "options") == 0) {
            has_options = true;
            if (!cyd_json_eat(json, '[')) {
                set_error(err, err_cap, "options must be an array of strings");
                return false;
            }
            if (!cyd_json_eat(json, ']')) {
                do {
                    if (option_count >= CYD_ENTITY_OPTIONS_MAX) {
                        set_error(err, err_cap, "options accepts at most %d entries",
                                  CYD_ENTITY_OPTIONS_MAX);
                        return false;
                    }
                    if (!read_string(json, option_buf[option_count], CYD_OPTION_LEN, err, err_cap,
                                     "option")) {
                        return false;
                    }
                    option_count++;
                } while (cyd_json_eat(json, ','));
                if (!cyd_json_eat(json, ']')) {
                    set_error(err, err_cap, "unterminated options array");
                    return false;
                }
            }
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
    if (row->type != CYD_ROW_DIVIDER && row->type != CYD_ROW_MESSAGE &&
        row->type != CYD_ROW_CLOCK && row->label[0] == '\0') {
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
    if (row->entity[0] != '\0' && !is_entity_chars(row->entity)) {
        set_error(err, err_cap, "entity \"%s\" must be [a-z0-9_.]+", row->entity);
        return false;
    }
    if (row->attr[0] != '\0' && !is_attr_chars(row->attr)) {
        set_error(err, err_cap, "attr \"%s\" must be [a-z0-9_]+", row->attr);
        return false;
    }

    // New fields are type-specific: reject a field that belongs to a different row shape rather
    // than silently ignoring it (same strictness as the unknown-field rule above).
    const bool has_climate_fields =
        has_current_value || has_current_unit || has_target_value;
    const bool has_message_fields = has_sender || has_text || has_ts;
    switch (row->type) {
        case CYD_ROW_CLIMATE:
            if (has_action || has_on || has_service || has_field || has_value || has_items ||
                has_message_fields || has_domain || has_options || has_seconds || has_show_date) {
                set_error(err, err_cap,
                          "climate row \"%s\" accepts label, entity, current_value, current_unit, "
                          "target_value, unit, min, max and step only",
                          row->id);
                return false;
            }
            if (row->entity[0] == '\0' || !entity_in_domain(row->entity, "climate")) {
                set_error(err, err_cap, "climate row \"%s\" needs a climate.* entity", row->id);
                return false;
            }
            if (!has_min) row->min_m = 5000;
            if (!has_max) row->max_m = 30000;
            if (!has_step) row->step_m = 500;
            if (row->step_m <= 0 || row->max_m <= row->min_m) {
                set_error(err, err_cap, "climate row \"%s\" has an invalid range", row->id);
                return false;
            }
            break;
        case CYD_ROW_MULTI_STATUS:
        case CYD_ROW_SCENE_BAR:
            if (has_action || has_on || has_service || has_field || has_value || has_unit ||
                has_min || has_max || has_step || row->entity[0] != '\0' || row->attr[0] != '\0' ||
                has_climate_fields || has_message_fields || has_domain || has_options ||
                has_seconds || has_show_date) {
                set_error(err, err_cap,
                          "%s row \"%s\" accepts id, label and items only",
                          row->type == CYD_ROW_MULTI_STATUS ? "multi_status" : "scene_bar",
                          row->id);
                return false;
            }
            if (!has_items) {
                set_error(err, err_cap, "row \"%s\" needs items", row->id);
                return false;
            }
            if (row->type == CYD_ROW_MULTI_STATUS) {
                if (item_count > CYD_MULTI_ITEMS_MAX) {
                    set_error(err, err_cap, "multi_status row \"%s\" accepts at most %d items",
                              row->id, CYD_MULTI_ITEMS_MAX);
                    return false;
                }
                for (int i = 0; i < item_count; i++) {
                    if ((item_flags[i] & ITEM_HAS_ATTR) && item_buf[i].entity[0] == '\0') {
                        set_error(err, err_cap, "item attr requires an entity");
                        return false;
                    }
                    row->multi_items[i] = item_buf[i];
                }
                row->item_count = (uint8_t)item_count;
            } else {
                for (int i = 0; i < item_count; i++) {
                    if (item_flags[i] &
                        (ITEM_HAS_VALUE | ITEM_HAS_UNIT | ITEM_HAS_ATTR | ITEM_HAS_TONE)) {
                        set_error(err, err_cap,
                                  "scene_bar item accepts label and entity only");
                        return false;
                    }
                    if (strlen(item_buf[i].label) > 10) {
                        set_error(err, err_cap, "scene_bar label \"%s\" is too long (max 10)",
                                  item_buf[i].label);
                        return false;
                    }
                    if (item_buf[i].entity[0] == '\0' ||
                        !entity_in_domain(item_buf[i].entity, "scene")) {
                        set_error(err, err_cap, "scene_bar item needs a scene.* entity");
                        return false;
                    }
                    copy_str(row->scene_items[i].label, sizeof(row->scene_items[i].label),
                             item_buf[i].label);
                    copy_str(row->scene_items[i].entity, sizeof(row->scene_items[i].entity),
                             item_buf[i].entity);
                }
                row->item_count = (uint8_t)item_count;
            }
            break;
        case CYD_ROW_MESSAGE:
            if (has_action || has_on || has_service || has_field || has_unit || has_min ||
                has_max || has_step || row->entity[0] != '\0' || row->attr[0] != '\0' ||
                has_climate_fields || has_items || has_domain || has_options || has_seconds ||
                has_show_date) {
                set_error(err, err_cap, "message row \"%s\" accepts sender, text and ts only", row->id);
                return false;
            }
            if (!has_text && has_value) {
                copy_str(row->message.text, sizeof(row->message.text), row->value);
                has_text = true;
            }
            // `value` is an input alias, not stored twice: the canonical document carries `text`.
            row->value[0] = '\0';
            row->value_m = 0;
            if (row->message.sender[0] == '\0' || !has_text || row->message.text[0] == '\0') {
                set_error(err, err_cap, "message row \"%s\" needs sender and text", row->id);
                return false;
            }
            break;
        case CYD_ROW_ENTITY: {
            if (has_action || has_on || has_service || has_field || has_unit || has_items ||
                has_climate_fields || has_message_fields || row->attr[0] != '\0' || has_seconds ||
                has_show_date) {
                set_error(err, err_cap,
                          "entity row \"%s\" accepts label, entity, domain, options, min, max, "
                          "step, value and tone only",
                          row->id);
                return false;
            }
            if (row->entity[0] == '\0') {
                set_error(err, err_cap, "entity row \"%s\" needs an entity", row->id);
                return false;
            }
            char inferred[24];
            if (!cyd_entity_domain_of(row->entity, inferred, sizeof(inferred))) {
                set_error(err, err_cap, "entity row \"%s\" needs a domain.name entity", row->id);
                return false;
            }
            if (!cyd_entity_domain_allowed(inferred)) {
                set_error(err, err_cap,
                          "entity row \"%s\" domain \"%s\" is not supported (light, switch, fan, "
                          "cover, lock, media_player, vacuum, scene, select, input_select, number, "
                          "input_number)",
                          row->id, inferred);
                return false;
            }
            if (has_domain && strcmp(entity_domain, inferred) != 0) {
                set_error(err, err_cap, "entity row \"%s\" domain \"%s\" does not match entity \"%s\"",
                          row->id, entity_domain, row->entity);
                return false;
            }
            const bool is_select =
                strcmp(inferred, "select") == 0 || strcmp(inferred, "input_select") == 0;
            const bool is_number =
                strcmp(inferred, "number") == 0 || strcmp(inferred, "input_number") == 0;
            if (is_select) {
                if (!has_options || option_count == 0) {
                    set_error(err, err_cap, "select row \"%s\" needs 1-%d options", row->id,
                              CYD_ENTITY_OPTIONS_MAX);
                    return false;
                }
            } else if (has_options) {
                set_error(err, err_cap, "options are only valid on a select or input_select row");
                return false;
            }
            if (is_number) {
                if (!has_min) row->min_m = 0;
                if (!has_max) row->max_m = 100000;
                if (!has_step) row->step_m = 1000;
                if (row->step_m <= 0 || row->max_m <= row->min_m) {
                    set_error(err, err_cap, "number row \"%s\" has an invalid range", row->id);
                    return false;
                }
            } else if (has_min || has_max || has_step) {
                set_error(err, err_cap, "min, max and step are only valid on a number row");
                return false;
            }
            for (int i = 0; i < option_count; i++) {
                const char *option = option_buf[i];
                if (option[0] == '\0') {
                    set_error(err, err_cap, "option %d is empty", i);
                    return false;
                }
                for (const char *p = option; *p != '\0'; p++) {
                    const unsigned char c = (unsigned char)*p;
                    if (c < 0x20 || c == '"' || c == '\\') {
                        set_error(err, err_cap,
                                  "option \"%s\" must not contain quotes, backslashes or control "
                                  "characters",
                                  option);
                        return false;
                    }
                }
                copy_str(row->entity_options[i].label, CYD_OPTION_LEN, option);
            }
            row->item_count = (uint8_t)option_count;
            break;
        }
        case CYD_ROW_TIMER:
            if (has_action || has_on || has_service || has_field || has_value || has_unit ||
                has_min || has_max || has_step || has_tone || row->entity[0] != '\0' ||
                row->attr[0] != '\0' || has_items || has_climate_fields || has_message_fields ||
                has_domain || has_options || has_show_date) {
                set_error(err, err_cap, "timer row \"%s\" accepts label and seconds only", row->id);
                return false;
            }
            if (!has_seconds || row->timer.seconds == 0) {
                set_error(err, err_cap, "timer row \"%s\" needs seconds (1..%u)", row->id,
                          (unsigned)CYD_TIMER_MAX_SECONDS);
                return false;
            }
            // Runtime state is RAM-only: every parse starts a timer idle at its full duration.
            row->timer.state = CYD_TIMER_IDLE;
            row->timer.remaining_ms = row->timer.seconds * 1000u;
            row->timer.deadline_ms = 0;
            break;
        case CYD_ROW_CLOCK:
            if (has_action || has_on || has_service || has_field || has_value || has_unit ||
                has_min || has_max || has_step || has_tone || row->entity[0] != '\0' ||
                row->attr[0] != '\0' || has_items || has_climate_fields || has_message_fields ||
                has_domain || has_options || has_seconds) {
                set_error(err, err_cap, "clock row \"%s\" accepts label and showDate only", row->id);
                return false;
            }
            // showDate defaults to true (a time with its date line) when omitted.
            if (!has_show_date) {
                row->clock.show_date = true;
            }
            break;
        default:
            if (has_items || has_climate_fields || has_message_fields || has_domain || has_options ||
                has_seconds || has_show_date) {
                set_error(err, err_cap, "field is not valid for row \"%s\"", row->id);
                return false;
            }
            break;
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
    if (row->type == CYD_ROW_ACTION && row->action.kind == CYD_ACTION_HA_EVENT) {
        if (row->action.event[0] == '\0') {
            set_error(err, err_cap, "ha_event action \"%s\" needs an event name", row->id);
            return false;
        }
        // HA event types use the same [a-z0-9_]+ charset as a service name; it becomes a URL path.
        if (!is_attr_chars(row->action.event)) {
            set_error(err, err_cap, "ha_event event \"%s\" must be [a-z0-9_]+", row->action.event);
            return false;
        }
        if (row->action.domain[0] != '\0' || row->action.service[0] != '\0' ||
            row->action.entity[0] != '\0') {
            set_error(err, err_cap, "ha_event action \"%s\" accepts event and data only", row->id);
            return false;
        }
        if (action_data_object) {
            set_error(err, err_cap, "ha_event action \"%s\" needs data as a string", row->id);
            return false;
        }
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
            if (!read_theme(&cursor, &out->theme, err, err_cap)) {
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

// --- screen_edit: a small body for clients that cannot post a whole screen -------------------------
//
// The edit document is {title?, theme?, clear?, set?: [row], delete?: [id]}. One `set` row is well
// under a kilobyte, so a client whose HTTP stack switches to Transfer-Encoding: chunked above ~975
// bytes can still change a screen (esp_http_server answers any chunked request with 501).
//
// The document is parsed in one pass, then applied in a fixed order independent of member order:
// clear, delete, set, title/theme. `set` inserts by id or replaces the row that already has it, so a
// row keeps its position. Rows are parsed only once the deletions are done, so a divider's private
// id (divider-<position>, as in screen_set) names its final position.
//
// Two buffers are function-static rather than automatic: cyd_row_t is 720 bytes and the edit runs on
// the 6144-byte HTTP worker (the same reason cyd_model_set_json parses into a static screen). The
// caller serialises: cyd_model_edit_json holds the model lock, and the host tests are single-threaded.
typedef struct {
    const char *start;
    size_t len;
} edit_span_t;

static cyd_row_t s_edit_row;
static char s_edit_ids[CYD_MAX_ROWS][CYD_ID_LEN];

esp_err_t cyd_model_apply_edit(cyd_screen_t *screen, const char *json, size_t len, char *err,
                               size_t err_cap) {
    if (err != NULL && err_cap > 0) {
        err[0] = '\0';
    }
    if (len == 0 || len > SCREEN_JSON_MAX) {
        set_error(err, err_cap, "edit document must be 1..%d bytes", SCREEN_JSON_MAX);
        return ESP_ERR_INVALID_SIZE;
    }
    if (screen == NULL) {
        set_error(err, err_cap, "edit needs a screen");
        return ESP_ERR_INVALID_ARG;
    }

    char title[CYD_TITLE_LEN] = "";
    bool has_title = false;
    bool has_theme = false;
    bool clear_rows = false;
    bool have_member = false;
    cyd_theme_t theme = screen->theme;
    edit_span_t delete_ids[CYD_MAX_ROWS];
    int delete_count = 0;
    edit_span_t set_rows[CYD_MAX_ROWS];
    int set_count = 0;

    cyd_json_t cursor;
    cyd_json_init(&cursor, json, len);
    if (!cyd_json_eat(&cursor, '{')) {
        set_error(err, err_cap, "edit must be a JSON object");
        return ESP_ERR_INVALID_ARG;
    }
    if (!cyd_json_eat(&cursor, '}')) {
        do {
            char name[24];
            if (!cyd_json_member(&cursor, name, sizeof(name))) {
                set_error(err, err_cap, "edit member must be a name");
                return ESP_ERR_INVALID_ARG;
            }
            if (strcmp(name, "title") == 0) {
                if (!read_string(&cursor, title, sizeof(title), err, err_cap, "title")) {
                    return ESP_ERR_INVALID_ARG;
                }
                has_title = true;
            } else if (strcmp(name, "theme") == 0) {
                if (!read_theme(&cursor, &theme, err, err_cap)) {
                    return ESP_ERR_INVALID_ARG;
                }
                has_theme = true;
            } else if (strcmp(name, "clear") == 0) {
                if (!cyd_json_bool(&cursor, &clear_rows)) {
                    set_error(err, err_cap, "clear must be true or false");
                    return ESP_ERR_INVALID_ARG;
                }
            } else if (strcmp(name, "delete") == 0) {
                if (!cyd_json_eat(&cursor, '[')) {
                    set_error(err, err_cap, "delete must be an array of row ids");
                    return ESP_ERR_INVALID_ARG;
                }
                if (!cyd_json_eat(&cursor, ']')) {
                    do {
                        if (delete_count >= CYD_MAX_ROWS) {
                            set_error(err, err_cap, "delete accepts at most %d ids", CYD_MAX_ROWS);
                            return ESP_ERR_INVALID_ARG;
                        }
                        if (cyd_json_peek(&cursor) != '"' ||
                            !cyd_json_raw(&cursor, &delete_ids[delete_count].start,
                                          &delete_ids[delete_count].len)) {
                            set_error(err, err_cap, "each delete entry must be a row id string");
                            return ESP_ERR_INVALID_ARG;
                        }
                        delete_count++;
                    } while (cyd_json_eat(&cursor, ','));
                    if (!cyd_json_eat(&cursor, ']')) {
                        set_error(err, err_cap, "unterminated delete array");
                        return ESP_ERR_INVALID_ARG;
                    }
                }
            } else if (strcmp(name, "set") == 0) {
                if (!cyd_json_eat(&cursor, '[')) {
                    set_error(err, err_cap, "set must be an array of row objects");
                    return ESP_ERR_INVALID_ARG;
                }
                if (!cyd_json_eat(&cursor, ']')) {
                    do {
                        if (set_count >= CYD_MAX_ROWS) {
                            set_error(err, err_cap, "set accepts at most %d rows", CYD_MAX_ROWS);
                            return ESP_ERR_INVALID_ARG;
                        }
                        if (cyd_json_peek(&cursor) != '{' ||
                            !cyd_json_raw(&cursor, &set_rows[set_count].start,
                                          &set_rows[set_count].len)) {
                            set_error(err, err_cap, "each set entry must be a row object");
                            return ESP_ERR_INVALID_ARG;
                        }
                        set_count++;
                    } while (cyd_json_eat(&cursor, ','));
                    if (!cyd_json_eat(&cursor, ']')) {
                        set_error(err, err_cap, "unterminated set array");
                        return ESP_ERR_INVALID_ARG;
                    }
                }
            } else {
                set_error(err, err_cap, "unknown field \"%s\"", name);
                return ESP_ERR_INVALID_ARG;
            }
            have_member = true;
        } while (cyd_json_eat(&cursor, ','));
        if (!cyd_json_eat(&cursor, '}')) {
            set_error(err, err_cap, "unterminated edit object");
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (cyd_json_peek(&cursor) != '\0') {
        set_error(err, err_cap, "trailing data after the edit object");
        return ESP_ERR_INVALID_ARG;
    }
    if (!have_member) {
        set_error(err, err_cap, "edit is empty (title, theme, clear, set, delete)");
        return ESP_ERR_INVALID_ARG;
    }

    // Apply on the caller's scratch copy: a rejection leaves it half-edited, and the caller discards
    // it, so the live screen only ever sees a complete, validated edit.
    if (clear_rows) {
        screen->row_count = 0;
    }
    for (int i = 0; i < delete_count; i++) {
        char id[CYD_ID_LEN] = "";
        cyd_json_t id_cursor;
        cyd_json_init(&id_cursor, delete_ids[i].start, delete_ids[i].len);
        if (!cyd_json_string(&id_cursor, id, sizeof(id))) {
            set_error(err, err_cap, "each delete entry must be a row id string");
            return ESP_ERR_INVALID_ARG;
        }
        if (!is_slug(id)) {
            set_error(err, err_cap, "delete id \"%s\" must be lowercase [a-z0-9-]", id);
            return ESP_ERR_INVALID_ARG;
        }
        int at = -1;
        for (int r = 0; r < screen->row_count; r++) {
            if (strcmp(screen->rows[r].id, id) == 0) {
                at = r;
                break;
            }
        }
        if (at < 0) {
            set_error(err, err_cap, "unknown row id \"%s\"", id);
            return ESP_ERR_INVALID_ARG;
        }
        for (int r = at; r + 1 < screen->row_count; r++) {
            screen->rows[r] = screen->rows[r + 1];
        }
        screen->row_count--;
    }
    for (int i = 0; i < set_count; i++) {
        cyd_json_t row_cursor;
        cyd_json_init(&row_cursor, set_rows[i].start, set_rows[i].len);
        if (!parse_row(&row_cursor, &s_edit_row, screen->row_count, err, err_cap)) {
            return ESP_ERR_INVALID_ARG;
        }
        if (row_cursor.p != row_cursor.end) {
            set_error(err, err_cap, "trailing data after a set row");
            return ESP_ERR_INVALID_ARG;
        }
        for (int j = 0; j < i; j++) {
            if (strcmp(s_edit_ids[j], s_edit_row.id) == 0) {
                set_error(err, err_cap, "duplicate row id \"%s\" in set", s_edit_row.id);
                return ESP_ERR_INVALID_ARG;
            }
        }
        copy_str(s_edit_ids[i], CYD_ID_LEN, s_edit_row.id);
        int at = -1;
        for (int r = 0; r < screen->row_count; r++) {
            if (strcmp(screen->rows[r].id, s_edit_row.id) == 0) {
                at = r;
                break;
            }
        }
        if (at >= 0) {
            screen->rows[at] = s_edit_row;
        } else if (screen->row_count < CYD_MAX_ROWS) {
            screen->rows[screen->row_count++] = s_edit_row;
        } else {
            set_error(err, err_cap, "at most %d rows are allowed (delete or clear first)", CYD_MAX_ROWS);
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (has_title) {
        copy_str(screen->title, sizeof(screen->title), title);
    }
    if (has_theme) {
        screen->theme = theme;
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
        case CYD_ROW_CLIMATE: return "climate";
        case CYD_ROW_MULTI_STATUS: return "multi_status";
        case CYD_ROW_SCENE_BAR: return "scene_bar";
        case CYD_ROW_MESSAGE: return "message";
        case CYD_ROW_ENTITY: return "entity";
        case CYD_ROW_TIMER: return "timer";
        case CYD_ROW_CLOCK: return "clock";
        case CYD_ROW_STATUS:
        default: return "status";
    }
}

static void write_action(writer_t *w, const cyd_action_t *action) {
    w_raw(w, "{\"kind\":");
    switch (action->kind) {
        case CYD_ACTION_HA: w_string(w, "ha"); break;
        case CYD_ACTION_HA_SCENE: w_string(w, "ha_scene"); break;
        case CYD_ACTION_HA_EVENT: w_string(w, "ha_event"); break;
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

static void write_multi_items(writer_t *w, const cyd_row_t *row) {
    w_raw(w, ",\"items\":[");
    for (int i = 0; i < row->item_count; i++) {
        const cyd_multi_item_t *item = &row->multi_items[i];
        if (i > 0) w_raw(w, ",");
        w_raw(w, "{\"label\":"); w_string(w, item->label);
        if (item->value[0] != '\0') {
            w_raw(w, ",\"value\":"); w_string(w, item->value);
        }
        if (item->unit[0] != '\0') {
            w_raw(w, ",\"unit\":"); w_string(w, item->unit);
        }
        if (item->entity[0] != '\0') {
            w_raw(w, ",\"entity\":"); w_string(w, item->entity);
        }
        if (item->attr[0] != '\0') {
            w_raw(w, ",\"attr\":"); w_string(w, item->attr);
        }
        if (item->tone != CYD_TONE_DEFAULT) {
            w_raw(w, ",\"tone\":"); w_string(w, cyd_tone_name(item->tone));
        }
        w_raw(w, "}");
    }
    w_raw(w, "]");
}

static void write_scene_items(writer_t *w, const cyd_row_t *row) {
    w_raw(w, ",\"items\":[");
    for (int i = 0; i < row->item_count; i++) {
        if (i > 0) w_raw(w, ",");
        w_raw(w, "{\"label\":"); w_string(w, row->scene_items[i].label);
        w_raw(w, ",\"entity\":"); w_string(w, row->scene_items[i].entity);
        w_raw(w, "}");
    }
    w_raw(w, "]");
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
            case CYD_ROW_CLIMATE:
                w_raw(&w, ",\"entity\":"); w_string(&w, row->entity);
                w_raw(&w, ",\"current_value\":"); w_milli(&w, row->climate.current_value_m);
                if (row->climate.current_unit[0] != '\0') {
                    w_raw(&w, ",\"current_unit\":"); w_string(&w, row->climate.current_unit);
                }
                w_raw(&w, ",\"target_value\":"); w_milli(&w, row->climate.target_value_m);
                if (row->unit[0] != '\0') { w_raw(&w, ",\"unit\":"); w_string(&w, row->unit); }
                w_raw(&w, ",\"min\":"); w_milli(&w, row->min_m);
                w_raw(&w, ",\"max\":"); w_milli(&w, row->max_m);
                w_raw(&w, ",\"step\":"); w_milli(&w, row->step_m);
                break;
            case CYD_ROW_MULTI_STATUS:
                write_multi_items(&w, row);
                break;
            case CYD_ROW_SCENE_BAR:
                write_scene_items(&w, row);
                break;
            case CYD_ROW_MESSAGE:
                w_raw(&w, ",\"sender\":"); w_string(&w, row->message.sender);
                w_raw(&w, ",\"text\":"); w_string(&w, row->message.text);
                if (row->message.ts != 0) {
                    char ts[20];
                    snprintf(ts, sizeof(ts), ",\"ts\":%lu", (unsigned long)row->message.ts);
                    w_raw(&w, ts);
                }
                break;
            case CYD_ROW_ENTITY: {
                w_raw(&w, ",\"entity\":"); w_string(&w, row->entity);
                // Live state is written so screen_get shows it; re-posting it is accepted as the
                // initial value and the poller refreshes it within one cycle.
                if (row->value[0] != '\0') { w_raw(&w, ",\"value\":"); w_string(&w, row->value); }
                if (row->tone != CYD_TONE_DEFAULT) {
                    w_raw(&w, ",\"tone\":"); w_string(&w, cyd_tone_name(row->tone));
                }
                if (row->item_count > 0) {
                    w_raw(&w, ",\"options\":[");
                    for (int i = 0; i < row->item_count && i < CYD_ENTITY_OPTIONS_MAX; i++) {
                        if (i > 0) w_raw(&w, ",");
                        w_string(&w, row->entity_options[i].label);
                    }
                    w_raw(&w, "]");
                }
                if (cyd_entity_is_number(row)) {
                    w_raw(&w, ",\"min\":"); w_milli(&w, row->min_m);
                    w_raw(&w, ",\"max\":"); w_milli(&w, row->max_m);
                    w_raw(&w, ",\"step\":"); w_milli(&w, row->step_m);
                }
                break;
            }
            case CYD_ROW_TIMER: {
                char seconds[16];
                snprintf(seconds, sizeof(seconds), ",\"seconds\":%lu",
                         (unsigned long)row->timer.seconds);
                w_raw(&w, seconds);
                break;
            }
            case CYD_ROW_CLOCK:
                w_raw(&w, row->clock.show_date ? ",\"showDate\":true" : ",\"showDate\":false");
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
