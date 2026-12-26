#include "app.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "entity.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"
#include "events.h"
#include "ha.h"
#include "lvgl.h"
#include "net/wifi.h"
#include "ui.h"
#include "ui/ui_logic.h"

static const char *TAG = "app";

static bool s_showing_welcome;

// cyd_screen_t is ~5.8 KB; neither the 6 KB main task nor the 10 KB LVGL task should hold one on the
// stack (F15). The compiled welcome/ready builders allocate a transient copy instead.
static cyd_screen_t *alloc_screen(void) {
    return malloc(sizeof(cyd_screen_t));
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (cap == 0) return;
    strncpy(dst, src, cap - 1);
    dst[cap - 1] = '\0';
}

static void add_status(cyd_screen_t *screen, const char *id, const char *label, const char *value,
                       const char *unit, cyd_tone_t tone) {
    if (screen->row_count >= CYD_MAX_ROWS) return;
    cyd_row_t *row = &screen->rows[screen->row_count++];
    memset(row, 0, sizeof(*row));
    row->type = CYD_ROW_STATUS;
    copy_str(row->id, sizeof(row->id), id);
    copy_str(row->label, sizeof(row->label), label);
    copy_str(row->value, sizeof(row->value), value);
    if (unit != NULL) copy_str(row->unit, sizeof(row->unit), unit);
    row->tone = tone;
}

static void add_divider(cyd_screen_t *screen) {
    if (screen->row_count >= CYD_MAX_ROWS) return;
    cyd_row_t *row = &screen->rows[screen->row_count++];
    memset(row, 0, sizeof(*row));
    row->type = CYD_ROW_DIVIDER;
}

static void add_event_action(cyd_screen_t *screen, const char *id, const char *label,
                             const char *event) {
    if (screen->row_count >= CYD_MAX_ROWS) return;
    cyd_row_t *row = &screen->rows[screen->row_count++];
    memset(row, 0, sizeof(*row));
    row->type = CYD_ROW_ACTION;
    copy_str(row->id, sizeof(row->id), id);
    copy_str(row->label, sizeof(row->label), label);
    row->action.kind = CYD_ACTION_EVENT;
    copy_str(row->action.event, sizeof(row->action.event), event);
}

void cyd_app_show_welcome(bool already_locked) {
    cyd_screen_t *screen = alloc_screen();
    if (screen == NULL) {
        return;
    }
    memset(screen, 0, sizeof(*screen));
    screen->theme = cyd_model_theme(); // compiled screens keep the human's chosen preset
    copy_str(screen->title, sizeof(screen->title), "cyd4agents");
    add_status(screen, "welcome", "Welcome", "Ready to serve", NULL, CYD_TONE_OK);
    add_status(screen, "hint", "Tap OK to continue", "", NULL, CYD_TONE_MUTED);
    add_divider(screen);
    add_event_action(screen, "ok", "OK", "welcome_ok");
    cyd_model_set(screen);
    free(screen);
    s_showing_welcome = true;
    cyd_ui_sync(already_locked);
}

static void format_heap(char *out, size_t cap) {
    snprintf(out, cap, "%uK", (unsigned)(heap_caps_get_free_size(MALLOC_CAP_8BIT) / 1024));
}

void cyd_app_show_ready(bool already_locked) {
    cyd_screen_t *screen = alloc_screen();
    if (screen == NULL) {
        return;
    }
    memset(screen, 0, sizeof(*screen));
    screen->theme = cyd_model_theme(); // compiled screens keep the human's chosen preset
    copy_str(screen->title, sizeof(screen->title), "cyd4agents");

    const char *ip = cyd_wifi_ip_string();
    add_status(screen, "wifi", "Network", ip != NULL ? ip : "offline", NULL,
               ip != NULL ? CYD_TONE_OK : CYD_TONE_ERR);
    add_status(screen, "api", "Agent API", "MCP on port 80", NULL, CYD_TONE_OK);
    char heap[16];
    format_heap(heap, sizeof(heap));
    add_status(screen, "heap", "Memory", heap, NULL, CYD_TONE_MUTED);
    add_divider(screen);
    add_status(screen, "hint", "Ready for agents", "", NULL, CYD_TONE_MUTED);
    add_event_action(screen, "welcome", "Show welcome", "show_welcome");
    cyd_model_set(screen);
    free(screen);
    s_showing_welcome = false;
    cyd_ui_sync(already_locked);
    ESP_LOGI(TAG, "ready screen: ip=%s", ip != NULL ? ip : "offline");
}

static void emit_event(const cyd_row_t *row, const char *data) {
    cyd_events_add(row->id, "tap", data != NULL ? data : "");
}

static void step_row(const cyd_row_t *row, int direction) {
    int32_t value = row->value_m + direction * row->step_m;
    if (value < row->min_m) value = row->min_m;
    if (value > row->max_m) value = row->max_m;
    if (value == row->value_m) {
        return;
    }
    char text[24];
    snprintf(text, sizeof(text), "%ld.%03ld", (long)(value / 1000), (long)(value % 1000));
    cyd_model_set_row_value(row->id, text, row->tone);

    char data[24];
    snprintf(data, sizeof(data), "%ld.%03ld", (long)(value / 1000), (long)(value % 1000));
    cyd_events_add(row->id, "step", data);

    if (row->entity[0] != '\0' && cyd_ha_configured()) {
        char body[64];
        char domain[20] = "homeassistant";
        const char *dot = strchr(row->entity, '.');
        if (dot != NULL && (size_t)(dot - row->entity) < sizeof(domain)) {
            memcpy(domain, row->entity, (size_t)(dot - row->entity));
            domain[dot - row->entity] = '\0';
        }
        snprintf(body, sizeof(body), "{\"%s\":%s}", row->field, data);
        // Queue it: the tap handler must return without waiting on HA (I16).
        cyd_ha_call_async(domain, row->service, row->entity, body, "Step failed");
    }
}

// Thermostat Apply: optimistically write the chosen target, then queue the HA set. The poller
// reconciles the displayed value on its next pass; a transport failure raises a deferred toast from
// the HA worker, so Apply never blocks the LVGL task (I16).
static void climate_set_cb(const cyd_row_t *row, int32_t target_m, bool from_lvgl) {
    if (row == NULL) return;
    cyd_model_set_row_climate(row->id, row->climate.current_value_m, row->climate.current_unit,
                              target_m, row->unit, row->min_m, row->max_m, row->step_m);
    cyd_ui_sync(from_lvgl);
    if (row->entity[0] != '\0' && cyd_ha_configured()) {
        char temp[24];
        char body[48];
        cyd_ui_format_milli(target_m, temp, sizeof(temp));
        snprintf(body, sizeof(body), "{\"temperature\":%s}", temp);
        cyd_ha_call_async("climate", "set_temperature", row->entity, body, "Set failed");
    }
}

// Scene button: queue scene.turn_on for the named entity; toast immediately only if it cannot be
// queued (the HA worker toasts a later transport failure).
static void scene_cb(const char *entity, bool from_lvgl) {
    if (entity == NULL || entity[0] == '\0') return;
    esp_err_t queued = ESP_ERR_INVALID_STATE;
    if (cyd_ha_configured()) {
        queued = cyd_ha_call_async("scene", "turn_on", entity, NULL, "Scene failed");
    }
    cyd_events_add("scene", "tap", "");
    if (queued != ESP_OK) {
        cyd_ui_toast("Scene failed", CYD_TONE_ERR);
    }
    cyd_ui_sync(from_lvgl);
}

// Entity sheet button: optimistic local state first, then queue the fixed HA service. The queue is
// non-blocking and the poller reconciles, so a slow or unreachable HA never freezes the panel (I16).
static void entity_set_cb(const cyd_row_t *row, int action, bool from_lvgl) {
    if (row == NULL || row->type != CYD_ROW_ENTITY) {
        cyd_ui_sync(from_lvgl);
        return;
    }
    cyd_entity_action_t actions[CYD_ENTITY_OPTIONS_MAX];
    const int count = cyd_entity_actions(row, actions, CYD_ENTITY_OPTIONS_MAX);
    if (action < 0 || action >= count) {
        cyd_ui_sync(from_lvgl);
        return;
    }
    const cyd_entity_action_t *chosen = &actions[action];
    int32_t number_m = row->value_m;

    switch (chosen->op) {
        case CYD_ENTITY_OP_ON:
            cyd_model_set_row_value(row->id, "on", CYD_TONE_OK);
            break;
        case CYD_ENTITY_OP_OFF:
            cyd_model_set_row_value(row->id, "off", CYD_TONE_MUTED);
            break;
        case CYD_ENTITY_OP_OPEN:
            cyd_model_set_row_value(row->id, "open", CYD_TONE_OK);
            break;
        case CYD_ENTITY_OP_CLOSE:
            cyd_model_set_row_value(row->id, "closed", CYD_TONE_MUTED);
            break;
        case CYD_ENTITY_OP_LOCK:
            cyd_model_set_row_value(row->id, "locked", CYD_TONE_MUTED);
            break;
        case CYD_ENTITY_OP_UNLOCK:
            cyd_model_set_row_value(row->id, "unlocked", CYD_TONE_OK);
            break;
        case CYD_ENTITY_OP_START:
            cyd_model_set_row_value(row->id, "cleaning", CYD_TONE_OK);
            break;
        case CYD_ENTITY_OP_PAUSE:
            cyd_model_set_row_value(row->id, "paused", CYD_TONE_MUTED);
            break;
        case CYD_ENTITY_OP_DOCK:
            cyd_model_set_row_value(row->id, "docked", CYD_TONE_MUTED);
            break;
        case CYD_ENTITY_OP_SELECT:
            if (chosen->option >= 0 && chosen->option < row->item_count) {
                cyd_model_set_row_value(row->id, row->entity_options[chosen->option].label,
                                        CYD_TONE_OK);
            }
            break;
        case CYD_ENTITY_OP_STEP_UP:
        case CYD_ENTITY_OP_STEP_DOWN: {
            char text[24];
            cyd_ui_format_milli(number_m, text, sizeof(text));
            cyd_model_set_row_entity(row->id, text, number_m, CYD_TONE_OK, false);
            break;
        }
        default:
            // STOP / PLAY_PAUSE / NEXT / PREVIOUS / ACTIVATE: the poller shows the true state.
            break;
    }
    cyd_events_add(row->id, "tap", chosen->service);

    if (cyd_ha_configured()) {
        char body[48];
        if (cyd_entity_action_body(row, chosen, number_m, body, sizeof(body))) {
            const char *data = strcmp(body, "{}") == 0 ? NULL : body;
            const esp_err_t queued =
                cyd_ha_call_async(chosen->domain, chosen->service, row->entity, data, "Action failed");
            if (queued != ESP_OK) {
                cyd_ui_toast("Action failed", CYD_TONE_ERR);
            }
        }
    }
    cyd_ui_sync(from_lvgl);
}

// Timer sheet button: Start/Pause/Reset mutate the RAM-only timer state (via the model, so the
// row repaints from the same snapshot) and record a `timer` event; a completion raises a
// Timer done alert and a timer_done event from the housekeeping tick (events.c).
static void timer_set_cb(const cyd_row_t *row, int op, bool from_lvgl) {
    if (row == NULL || row->type != CYD_ROW_TIMER) {
        cyd_ui_sync(from_lvgl);
        return;
    }
    bool changed = false;
    const bool found =
        cyd_model_timer_control(row->id, (cyd_timer_op_t)op, cyd_events_now_ms(), &changed);
    if (found && changed) {
        // Only a real control is an event: a tap on an already-running timer (or a stale sheet for
        // a row the screen no longer holds) must not record a phantom start/pause/reset.
        const char *name = op == CYD_TIMER_OP_START ? "start"
                           : op == CYD_TIMER_OP_PAUSE ? "pause"
                                                      : "reset";
        cyd_events_add(row->id, "timer", name);
    }
    cyd_ui_sync(from_lvgl);
}

void cyd_app_register_ui(void) {
    cyd_ui_set_action_cb(cyd_app_action);
    cyd_ui_set_climate_cb(climate_set_cb);
    cyd_ui_set_scene_cb(scene_cb);
    cyd_ui_set_entity_cb(entity_set_cb);
    cyd_ui_set_timer_cb(timer_set_cb);
}

void cyd_app_action(const cyd_row_t *row, cyd_row_part_t part, bool from_lvgl) {
    if (row == NULL) return;

    switch (row->type) {
        case CYD_ROW_CLIMATE:
            // The thermostat sheet is UI-owned; the action layer only opens it. Apply comes back
            // through climate_set_cb().
            cyd_ui_open_climate_modal(row);
            return;

        case CYD_ROW_ENTITY:
            // The entity sheet is UI-owned too; a button press comes back through entity_set_cb().
            cyd_ui_open_entity_modal(row);
            return;

        case CYD_ROW_MESSAGE:
            // The message detail sheet is UI-owned; tap opens the full text, close dismisses it.
            cyd_ui_open_message_modal(row);
            return;

        case CYD_ROW_TIMER:
            // The timer sheet is UI-owned; Start/Pause/Reset come back through timer_set_cb().
            cyd_ui_open_timer_modal(row);
            return;

        case CYD_ROW_ACTION:
            emit_event(row, (row->action.kind == CYD_ACTION_EVENT ||
                             row->action.kind == CYD_ACTION_HA_EVENT)
                                ? row->action.event
                                : "");
            if (row->action.kind == CYD_ACTION_EVENT) {
                if (strcmp(row->action.event, "welcome_ok") == 0) {
                    cyd_app_show_ready(from_lvgl);
                    return;
                }
                if (strcmp(row->action.event, "show_welcome") == 0) {
                    cyd_app_show_welcome(from_lvgl);
                    return;
                }
            } else if (row->action.kind == CYD_ACTION_HA_EVENT) {
                // Fire a Home Assistant event so HA (and through it an agent) learns about the tap
                // without anyone holding a call open. Queued off the LVGL task like every HA call.
                esp_err_t queued = ESP_ERR_INVALID_STATE;
                if (cyd_ha_configured()) {
                    queued = cyd_ha_event_async(row->action.event, row->action.data,
                                                "Event failed");
                }
                if (queued != ESP_OK) {
                    cyd_ui_toast("Event failed", CYD_TONE_ERR);
                }
            } else if (row->action.kind == CYD_ACTION_HA || row->action.kind == CYD_ACTION_HA_SCENE) {
                const char *domain = row->action.domain;
                const char *service = row->action.service;
                if (row->action.kind == CYD_ACTION_HA_SCENE) {
                    domain = "scene";
                    service = "turn_on";
                }
                cyd_ha_call_async(domain, service, row->action.entity, NULL, "Action failed");
            }
            break;

        case CYD_ROW_TOGGLE: {
            const bool on = !row->on;
            cyd_model_set_row_on(row->id, on);
            cyd_events_add(row->id, "toggle", on ? "on" : "off");
            if (row->entity[0] != '\0' && cyd_ha_configured()) {
                const char *service = row->service[0] != '\0' ? row->service : "toggle";
                cyd_ha_call_async("homeassistant", service, row->entity, NULL, "Toggle failed");
            }
            break;
        }

        case CYD_ROW_STEPPER:
            if (part == CYD_PART_MINUS) {
                step_row(row, -1);
            } else if (part == CYD_PART_PLUS) {
                step_row(row, +1);
            }
            break;

        case CYD_ROW_STATUS:
            emit_event(row, "");
            break;

        case CYD_ROW_DIVIDER:
        default:
            break;
    }
    cyd_ui_sync(from_lvgl);
}

bool cyd_app_showing_welcome(void) {
    return s_showing_welcome;
}

static char s_deferred_id[CYD_ID_LEN];

static void deferred_click_cb(void *arg) {
    (void)arg;
    // The dev tap hook also drives the UI-owned sheets (thermostat steps/apply, status toggle) and
    // answers a pending prompt when the id names an option.
    if (cyd_ui_debug_control(s_deferred_id)) {
        return;
    }
    cyd_prompt_t prompt;
    if (cyd_prompt_snapshot(&prompt) && prompt.active && !prompt.answered) {
        for (int i = 0; i < prompt.option_count; i++) {
            if (strcmp(prompt.options[i].id, s_deferred_id) == 0) {
                cyd_prompt_answer(prompt.id, prompt.options[i].id);
                return;
            }
        }
    }
    cyd_screen_t *screen = malloc(sizeof(*screen));
    if (screen == NULL) {
        return;
    }
    cyd_model_snapshot(screen);
    for (int i = 0; i < screen->row_count; i++) {
        if (strcmp(screen->rows[i].id, s_deferred_id) == 0) {
            cyd_app_action(&screen->rows[i], CYD_PART_WHOLE, true);
            break;
        }
    }
    free(screen);
}

bool cyd_app_click_deferred(const char *row_id) {
    if (row_id == NULL || strlen(row_id) >= sizeof(s_deferred_id)) {
        return false;
    }
    snprintf(s_deferred_id, sizeof(s_deferred_id), "%s", row_id);
    if (!lvgl_port_lock(1000)) {
        return false;
    }
    lv_async_call(deferred_click_cb, NULL);
    lvgl_port_unlock();
    return true;
}

void cyd_app_mark_agent_screen(void) {
    s_showing_welcome = false;
}
