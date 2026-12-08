#include "entity.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "ui/ui_logic.h"

typedef struct {
    const char *domain;
    const char *label;
    const char *service_domain;
    const char *service;
    cyd_entity_op_t op;
} entity_button_t;

// One row per sheet button. The table is static data: no caller text reaches a service name or a
// label, so an entity row cannot invent an HA call (a whitelisted domain only).
static const entity_button_t TOGGLE_BUTTONS[] = {
    {"light", "On", "homeassistant", "turn_on", CYD_ENTITY_OP_ON},
    {"light", "Off", "homeassistant", "turn_off", CYD_ENTITY_OP_OFF},
};
static const entity_button_t COVER_BUTTONS[] = {
    {"cover", "Open", "cover", "open_cover", CYD_ENTITY_OP_OPEN},
    {"cover", "Stop", "cover", "stop_cover", CYD_ENTITY_OP_STOP},
    {"cover", "Close", "cover", "close_cover", CYD_ENTITY_OP_CLOSE},
};
static const entity_button_t LOCK_BUTTONS[] = {
    {"lock", "Lock", "lock", "lock", CYD_ENTITY_OP_LOCK},
    {"lock", "Unlock", "lock", "unlock", CYD_ENTITY_OP_UNLOCK},
};
static const entity_button_t MEDIA_BUTTONS[] = {
    {"media_player", "Play/Pause", "media_player", "media_play_pause", CYD_ENTITY_OP_PLAY_PAUSE},
    {"media_player", "Next", "media_player", "next_track", CYD_ENTITY_OP_NEXT},
    {"media_player", "Previous", "media_player", "previous_track", CYD_ENTITY_OP_PREVIOUS},
};
static const entity_button_t VACUUM_BUTTONS[] = {
    {"vacuum", "Start", "vacuum", "start", CYD_ENTITY_OP_START},
    {"vacuum", "Pause", "vacuum", "pause", CYD_ENTITY_OP_PAUSE},
    {"vacuum", "Dock", "vacuum", "return_to_base", CYD_ENTITY_OP_DOCK},
};
static const entity_button_t SCENE_BUTTONS[] = {
    {"scene", "Activate", "scene", "turn_on", CYD_ENTITY_OP_ACTIVATE},
};

static bool domain_in(const char *const *list, size_t count, const char *domain) {
    if (domain == NULL) return false;
    for (size_t i = 0; i < count; i++) {
        if (strcmp(list[i], domain) == 0) return true;
    }
    return false;
}

static const char *const ENTITY_DOMAINS[] = {
    "light",  "switch",       "fan",          "cover",   "lock",  "media_player",
    "vacuum", "scene",        "select",       "input_select", "number", "input_number",
};

bool cyd_entity_domain_allowed(const char *domain) {
    return domain_in(ENTITY_DOMAINS, sizeof(ENTITY_DOMAINS) / sizeof(ENTITY_DOMAINS[0]), domain);
}

bool cyd_entity_domain_of(const char *entity, char *out, size_t cap) {
    if (entity == NULL || out == NULL || cap == 0) return false;
    const char *dot = strchr(entity, '.');
    if (dot == NULL || dot == entity || dot[1] == '\0') return false;
    const size_t len = (size_t)(dot - entity);
    if (len + 1 > cap) return false;
    memcpy(out, entity, len);
    out[len] = '\0';
    return true;
}

bool cyd_entity_is_number(const cyd_row_t *row) {
    if (row == NULL) return false;
    char domain[20];
    if (!cyd_entity_domain_of(row->entity, domain, sizeof(domain))) return false;
    return strcmp(domain, "number") == 0 || strcmp(domain, "input_number") == 0;
}

static int copy_buttons(const entity_button_t *buttons, int count, cyd_entity_action_t *out,
                        int cap) {
    int written = 0;
    for (int i = 0; i < count && written < cap; i++) {
        out[written].op = buttons[i].op;
        out[written].label = buttons[i].label;
        out[written].domain = buttons[i].service_domain;
        out[written].service = buttons[i].service;
        out[written].option = -1;
        written++;
    }
    return written;
}

int cyd_entity_actions(const cyd_row_t *row, cyd_entity_action_t *out, int cap) {
    if (row == NULL || out == NULL || cap <= 0) return 0;
    char domain[20];
    if (!cyd_entity_domain_of(row->entity, domain, sizeof(domain))) return 0;

    if (strcmp(domain, "select") == 0 || strcmp(domain, "input_select") == 0) {
        // Static literals: the action outlives this call, so it cannot point at the stack copy.
        const bool is_select = strcmp(domain, "select") == 0;
        const char *service_domain = is_select ? "select" : "input_select";
        const char *service = "select_option";
        int written = 0;
        for (int i = 0; i < row->item_count && i < CYD_ENTITY_OPTIONS_MAX && written < cap; i++) {
            out[written].op = CYD_ENTITY_OP_SELECT;
            out[written].label = row->entity_options[i].label;
            out[written].domain = service_domain;
            out[written].service = service;
            out[written].option = i;
            written++;
        }
        return written;
    }
    if (strcmp(domain, "number") == 0 || strcmp(domain, "input_number") == 0) {
        // The sheet renders these as a -/+ stepper (STEP_DOWN first so the indices are stable).
        static const char *const labels[2] = {"-", "+"};
        static const cyd_entity_op_t ops[2] = {CYD_ENTITY_OP_STEP_DOWN, CYD_ENTITY_OP_STEP_UP};
        const char *service_domain = strcmp(domain, "number") == 0 ? "number" : "input_number";
        int written = 0;
        for (int i = 0; i < 2 && written < cap; i++) {
            out[written].op = ops[i];
            out[written].label = labels[i];
            out[written].domain = service_domain;
            out[written].service = "set_value";
            out[written].option = -1;
            written++;
        }
        return written;
    }

    const entity_button_t *buttons = NULL;
    int count = 0;
    if (strcmp(domain, "lock") == 0) {
        buttons = LOCK_BUTTONS;
        count = (int)(sizeof(LOCK_BUTTONS) / sizeof(LOCK_BUTTONS[0]));
    } else if (strcmp(domain, "cover") == 0) {
        buttons = COVER_BUTTONS;
        count = (int)(sizeof(COVER_BUTTONS) / sizeof(COVER_BUTTONS[0]));
    } else if (strcmp(domain, "media_player") == 0) {
        buttons = MEDIA_BUTTONS;
        count = (int)(sizeof(MEDIA_BUTTONS) / sizeof(MEDIA_BUTTONS[0]));
    } else if (strcmp(domain, "vacuum") == 0) {
        buttons = VACUUM_BUTTONS;
        count = (int)(sizeof(VACUUM_BUTTONS) / sizeof(VACUUM_BUTTONS[0]));
    } else if (strcmp(domain, "scene") == 0) {
        buttons = SCENE_BUTTONS;
        count = (int)(sizeof(SCENE_BUTTONS) / sizeof(SCENE_BUTTONS[0]));
    } else if (strcmp(domain, "light") == 0 || strcmp(domain, "switch") == 0 ||
               strcmp(domain, "fan") == 0) {
        buttons = TOGGLE_BUTTONS;
        count = (int)(sizeof(TOGGLE_BUTTONS) / sizeof(TOGGLE_BUTTONS[0]));
        // The static table names "light" for its domain column; every toggle domain shares it.
    }
    if (buttons == NULL) return 0;
    return copy_buttons(buttons, count, out, cap);
}

void cyd_entity_state_text(const char *entity, const char *state, char *out, size_t cap) {
    if (out == NULL || cap == 0) return;
    const char *text = state != NULL && state[0] != '\0' ? state : "-";
    char domain[20];
    if (entity != NULL && cyd_entity_domain_of(entity, domain, sizeof(domain)) &&
        strcmp(domain, "scene") == 0 && strcmp(text, "unavailable") != 0 &&
        strcmp(text, "unknown") != 0 && strcmp(text, "-") != 0) {
        text = "Ready";
    }
    snprintf(out, cap, "%s", text);
}

cyd_tone_t cyd_entity_state_tone(const char *state) {
    if (state == NULL || state[0] == '\0') return CYD_TONE_DEFAULT;
    if (strcmp(state, "unavailable") == 0 || strcmp(state, "unknown") == 0) return CYD_TONE_ERR;
    if (strcmp(state, "on") == 0 || strcmp(state, "open") == 0 || strcmp(state, "opening") == 0 ||
        strcmp(state, "unlocked") == 0 || strcmp(state, "playing") == 0 ||
        strcmp(state, "cleaning") == 0 || strcmp(state, "active") == 0 || strcmp(state, "home") == 0) {
        return CYD_TONE_OK;
    }
    if (strcmp(state, "off") == 0 || strcmp(state, "closed") == 0 ||
        strcmp(state, "closing") == 0 || strcmp(state, "locked") == 0 || strcmp(state, "idle") == 0 ||
        strcmp(state, "paused") == 0 || strcmp(state, "docked") == 0 ||
        strcmp(state, "standby") == 0) {
        return CYD_TONE_MUTED;
    }
    return CYD_TONE_DEFAULT;
}

int32_t cyd_entity_step_milli(const cyd_row_t *row, int direction, int32_t value_m) {
    if (row == NULL) return value_m;
    return cyd_ui_step_milli(value_m, direction >= 0 ? 1 : -1, row->min_m, row->max_m, row->step_m);
}

bool cyd_entity_parse_number(const char *state, int32_t *milli) {
    if (state == NULL || state[0] == '\0' || milli == NULL) return false;
    char *end = NULL;
    const double value = strtod(state, &end);
    if (end == state || *end != '\0') return false;
    *milli = (int32_t)(value * 1000.0 + (value < 0 ? -0.5 : 0.5));
    return true;
}

bool cyd_entity_action_body(const cyd_row_t *row, const cyd_entity_action_t *action, int32_t number_m,
                            char *out, size_t cap) {
    if (row == NULL || action == NULL || out == NULL || cap == 0) return false;
    if (action->op == CYD_ENTITY_OP_SELECT) {
        if (action->option < 0 || action->option >= row->item_count ||
            action->option >= CYD_ENTITY_OPTIONS_MAX) {
            return false;
        }
        const char *option = row->entity_options[action->option].label;
        // The parser rejects quotes and backslashes; refuse defensively rather than emit bad JSON.
        if (strchr(option, '"') != NULL || strchr(option, '\\') != NULL) return false;
        const int n = snprintf(out, cap, "{\"option\":\"%s\"}", option);
        return n > 0 && (size_t)n < cap;
    }
    if (action->op == CYD_ENTITY_OP_STEP_DOWN || action->op == CYD_ENTITY_OP_STEP_UP) {
        char number[24];
        cyd_ui_format_milli(number_m, number, sizeof(number));
        const int n = snprintf(out, cap, "{\"value\":%s}", number);
        return n > 0 && (size_t)n < cap;
    }
    // An ON/OFF/OPEN/... service takes the entity alone (build_service_body adds entity_id).
    const int n = snprintf(out, cap, "{}");
    return n > 0 && (size_t)n < cap;
}
