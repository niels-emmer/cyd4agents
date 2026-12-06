#include "api.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "args.h"
#include "board.h"
#include "display/display.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "events.h"
#include "ha.h"
#include "json.h"
#include "model.h"
#include "net/wifi.h"
#include "screen_store.h"
#include "ui.h"

static const char *TAG = "api";

#define API_OUT_MAX 4096

static void set_err(char *err, size_t cap, const char *fmt, ...) {
    if (err == NULL || cap == 0) return;
    va_list args;
    va_start(args, fmt);
    vsnprintf(err, cap, fmt, args);
    va_end(args);
}

static void persist_screen(void) {
    if (!cyd_screen_store_ready()) return;
    char *json = malloc(API_OUT_MAX);
    if (json == NULL) return;
    if (cyd_model_to_json(json, API_OUT_MAX)) {
        cyd_screen_store_save(json, strlen(json));
    }
    free(json);
}

static cyd_api_result_t screen_get(char *out, size_t cap, char *err, size_t err_cap) {
    if (!cyd_model_to_json(out, cap)) {
        set_err(err, err_cap, "response buffer too small");
        return CYD_API_INTERNAL;
    }
    return CYD_API_OK;
}

static cyd_api_result_t screen_set(const char *args, size_t len, char *out, size_t cap, char *err,
                                   size_t err_cap) {
    const char *screen = NULL;
    size_t screen_len = 0;
    if (!args_find(args, len, "screen", &screen, &screen_len)) {
        set_err(err, err_cap, "screen is required");
        return CYD_API_BAD_REQUEST;
    }
    if (cyd_model_set_json(screen, screen_len, err, err_cap) != ESP_OK) {
        return CYD_API_BAD_REQUEST;
    }
    persist_screen();
    cyd_app_mark_agent_screen();
    cyd_ui_sync(false);
    snprintf(out, cap, "{\"rev\":%lu}", (unsigned long)cyd_model_rev());
    return CYD_API_OK;
}

static bool value_from_args(const char *args, size_t len, char *out, size_t cap) {
    const char *raw = NULL;
    size_t span = 0;
    if (!args_find(args, len, "value", &raw, &span)) return false;
    cyd_json_t cursor;
    cyd_json_init(&cursor, raw, span);
    if (cyd_json_peek(&cursor) == '"') {
        return cyd_json_string(&cursor, out, cap);
    }
    double number = 0;
    if (!cyd_json_number(&cursor, &number)) return false;
    const long milli = (long)(number * 1000.0 + (number < 0 ? -0.5 : 0.5));
    if (milli % 1000 == 0) {
        snprintf(out, cap, "%ld", milli / 1000);
    } else {
        snprintf(out, cap, "%ld.%03ld", milli / 1000, labs(milli % 1000));
        char *dot = strchr(out, '.');
        if (dot != NULL) {
            char *end = out + strlen(out) - 1;
            while (end > dot && *end == '0') *end-- = '\0';
            if (end == dot) *end = '\0';
        }
    }
    return true;
}

static cyd_api_result_t row_update(const char *args, size_t len, char *out, size_t cap, char *err,
                                   size_t err_cap) {
    char id[CYD_ID_LEN];
    if (!args_string(args, len, "id", id, sizeof(id)) || id[0] == '\0') {
        set_err(err, err_cap, "id is required");
        return CYD_API_BAD_REQUEST;
    }
    cyd_row_patch_t patch = {0};
    patch.has_value = value_from_args(args, len, patch.value, sizeof(patch.value));
    patch.has_on = args_bool(args, len, "on", &patch.on);
    char tone[12];
    if (args_string(args, len, "tone", tone, sizeof(tone))) {
        patch.has_tone = true;
        patch.tone = cyd_tone_parse(tone);
    }
    patch.has_label = args_string(args, len, "label", patch.label, sizeof(patch.label));
    if (!patch.has_value && !patch.has_on && !patch.has_tone && !patch.has_label) {
        set_err(err, err_cap, "nothing to update (value, on, tone, label)");
        return CYD_API_BAD_REQUEST;
    }
    if (!cyd_model_patch_row(id, &patch, err, err_cap)) {
        return CYD_API_BAD_REQUEST;
    }
    persist_screen();
    cyd_ui_sync(false);
    snprintf(out, cap, "{\"rev\":%lu}", (unsigned long)cyd_model_rev());
    return CYD_API_OK;
}

static cyd_api_result_t alert_call(const char *args, size_t len, char *out, size_t cap, char *err,
                                   size_t err_cap) {
    char title[CYD_ALERT_TITLE_LEN];
    if (!args_string(args, len, "title", title, sizeof(title)) || title[0] == '\0') {
        set_err(err, err_cap, "title is required");
        return CYD_API_BAD_REQUEST;
    }
    char body[CYD_ALERT_BODY_LEN] = "";
    char agent[CYD_AGENT_LEN] = "agent";
    char tone[12] = "warn";
    args_string(args, len, "body", body, sizeof(body));
    args_string(args, len, "agent", agent, sizeof(agent));
    args_string(args, len, "tone", tone, sizeof(tone));
    bool sticky = false;
    args_bool(args, len, "sticky", &sticky);
    long timeout = 6000;
    args_int(args, len, "timeoutMs", &timeout);
    if (timeout < 1000 || timeout > 60000) timeout = 6000;
    const uint32_t id = cyd_alerts_add(agent, title, body, cyd_tone_parse(tone), sticky,
                                       (uint32_t)timeout);
    snprintf(out, cap, "{\"id\":%lu}", (unsigned long)id);
    return CYD_API_OK;
}

static cyd_api_result_t dismiss_call(const char *args, size_t len, char *out, size_t cap, char *err,
                                     size_t err_cap) {
    long id = 0;
    if (!args_int(args, len, "id", &id)) {
        set_err(err, err_cap, "id is required");
        return CYD_API_BAD_REQUEST;
    }
    const bool ok = cyd_alerts_dismiss((uint32_t)id, false);
    snprintf(out, cap, "{\"ok\":%s}", ok ? "true" : "false");
    return CYD_API_OK;
}

static bool parse_options(const char *args, size_t len, cyd_prompt_option_t *options, int *count,
                          char *err, size_t err_cap) {
    const char *raw = NULL;
    size_t span = 0;
    if (!args_find(args, len, "options", &raw, &span)) {
        set_err(err, err_cap, "options is required");
        return false;
    }
    cyd_json_t cursor;
    cyd_json_init(&cursor, raw, span);
    if (!cyd_json_eat(&cursor, '[')) {
        set_err(err, err_cap, "options must be an array");
        return false;
    }
    *count = 0;
    if (cyd_json_eat(&cursor, ']')) {
        set_err(err, err_cap, "options must not be empty");
        return false;
    }
    do {
        if (*count >= CYD_PROMPT_OPTIONS) {
            set_err(err, err_cap, "at most %d options are supported", CYD_PROMPT_OPTIONS);
            return false;
        }
        const char *item = NULL;
        size_t item_len = 0;
        if (!cyd_json_raw(&cursor, &item, &item_len)) {
            set_err(err, err_cap, "option must be an object");
            return false;
        }
        cyd_prompt_option_t *option = &options[*count];
        memset(option, 0, sizeof(*option));
        if (!args_string(item, item_len, "id", option->id, sizeof(option->id)) ||
            !args_string(item, item_len, "label", option->label, sizeof(option->label))) {
            set_err(err, err_cap, "each option needs id and label");
            return false;
        }
        char tone[12] = "default";
        args_string(item, item_len, "tone", tone, sizeof(tone));
        option->tone = cyd_tone_parse(tone);
        (*count)++;
    } while (cyd_json_eat(&cursor, ','));
    if (!cyd_json_eat(&cursor, ']')) {
        set_err(err, err_cap, "unterminated options array");
        return false;
    }
    return true;
}

static void write_prompt_result(uint32_t prompt_id, const char *option, bool timed_out,
                                bool replaced, char *out, size_t cap) {
    if (option != NULL) {
        snprintf(out, cap, "{\"promptId\":%lu,\"option\":\"%s\"}", (unsigned long)prompt_id, option);
    } else if (replaced) {
        snprintf(out, cap, "{\"promptId\":%lu,\"replaced\":true}", (unsigned long)prompt_id);
    } else {
        snprintf(out, cap, "{\"promptId\":%lu,\"timeout\":true}", (unsigned long)prompt_id);
    }
}

static cyd_api_result_t ask_call(const char *args, size_t len, char *out, size_t cap, char *err,
                                 size_t err_cap) {
    char question[CYD_PROMPT_QUESTION_LEN];
    if (!args_string(args, len, "question", question, sizeof(question)) || question[0] == '\0') {
        set_err(err, err_cap, "question is required");
        return CYD_API_BAD_REQUEST;
    }
    char agent[CYD_AGENT_LEN] = "agent";
    args_string(args, len, "agent", agent, sizeof(agent));
    bool urgent = false;
    args_bool(args, len, "urgent", &urgent);
    long timeout = 25000;
    args_int(args, len, "timeoutMs", &timeout);
    if (timeout <= 0 || timeout > 25000) timeout = 25000;

    cyd_prompt_option_t options[CYD_PROMPT_OPTIONS];
    int count = 0;
    if (!parse_options(args, len, options, &count, err, err_cap)) {
        return CYD_API_BAD_REQUEST;
    }
    cyd_prompt_t created;
    if (!cyd_prompt_ask(agent, question, options, count, urgent, &created, err, err_cap)) {
        return CYD_API_BAD_REQUEST;
    }
    char option[CYD_PROMPT_OPTION_ID_LEN];
    bool timed_out = false, replaced = false, cancelled = false;
    const bool answered = cyd_prompt_wait(created.id, (uint32_t)timeout, option, sizeof(option),
                                          &timed_out, &replaced, &cancelled);
    if (answered) {
        write_prompt_result(created.id, option, false, false, out, cap);
    } else if (replaced) {
        write_prompt_result(created.id, NULL, false, true, out, cap);
    } else if (timed_out) {
        write_prompt_result(created.id, NULL, true, false, out, cap);
    } else {
        set_err(err, err_cap, "prompt was cancelled");
        return CYD_API_BAD_REQUEST;
    }
    return CYD_API_OK;
}

static cyd_api_result_t wait_call(const char *args, size_t len, char *out, size_t cap, char *err,
                                  size_t err_cap) {
    long id = 0;
    if (!args_int(args, len, "promptId", &id)) {
        set_err(err, err_cap, "promptId is required");
        return CYD_API_BAD_REQUEST;
    }
    long timeout = 25000;
    args_int(args, len, "timeoutMs", &timeout);
    if (timeout <= 0 || timeout > 25000) timeout = 25000;
    char option[CYD_PROMPT_OPTION_ID_LEN];
    bool timed_out = false, replaced = false, cancelled = false;
    const bool answered = cyd_prompt_wait((uint32_t)id, (uint32_t)timeout, option, sizeof(option),
                                          &timed_out, &replaced, &cancelled);
    if (answered) {
        write_prompt_result((uint32_t)id, option, false, false, out, cap);
    } else if (replaced) {
        write_prompt_result((uint32_t)id, NULL, false, true, out, cap);
    } else if (timed_out) {
        write_prompt_result((uint32_t)id, NULL, true, false, out, cap);
    } else if (cancelled) {
        set_err(err, err_cap, "prompt %ld is no longer pending", id);
        return CYD_API_BAD_REQUEST;
    } else {
        set_err(err, err_cap, "another request is waiting for an answer");
        return CYD_API_BAD_REQUEST;
    }
    return CYD_API_OK;
}

static cyd_api_result_t cancel_call(const char *args, size_t len, char *out, size_t cap, char *err,
                                    size_t err_cap) {
    long id = 0;
    if (!args_int(args, len, "promptId", &id)) {
        set_err(err, err_cap, "promptId is required");
        return CYD_API_BAD_REQUEST;
    }
    snprintf(out, cap, "{\"ok\":%s}", cyd_prompt_cancel((uint32_t)id, false) ? "true" : "false");
    return CYD_API_OK;
}

static cyd_api_result_t events_call(const char *args, size_t len, char *out, size_t cap, char *err,
                                    size_t err_cap) {
    long after = 0;
    args_int(args, len, "afterSeq", &after);
    uint32_t next = 0;
    if (!cyd_events_to_json((uint32_t)after, out, cap, &next)) {
        set_err(err, err_cap, "response buffer too small");
        return CYD_API_INTERNAL;
    }
    return CYD_API_OK;
}

static cyd_api_result_t presence_call(const char *args, size_t len, char *out, size_t cap, char *err,
                                      size_t err_cap) {
    char agent[CYD_AGENT_LEN];
    char state[CYD_AGENT_LEN];
    if (!args_string(args, len, "agent", agent, sizeof(agent)) ||
        !args_string(args, len, "state", state, sizeof(state))) {
        set_err(err, err_cap, "agent and state are required");
        return CYD_API_BAD_REQUEST;
    }
    char detail[41] = "";
    args_string(args, len, "detail", detail, sizeof(detail));
    cyd_presence_set(agent, state, detail);
    snprintf(out, cap, "{\"ok\":true}");
    return CYD_API_OK;
}

static cyd_api_result_t ha_states_call(const char *args, size_t len, char *out, size_t cap,
                                       char *err, size_t err_cap) {
    if (!cyd_ha_configured()) {
        set_err(err, err_cap, "home assistant is not configured");
        return CYD_API_UNAVAILABLE;
    }
    char entity[CYD_ENTITY_LEN] = "";
    char domain[24] = "";
    args_string(args, len, "entity", entity, sizeof(entity));
    args_string(args, len, "domain", domain, sizeof(domain));
    if (entity[0] != '\0' && !cyd_ha_valid_entity(entity)) {
        set_err(err, err_cap, "invalid entity");
        return CYD_API_BAD_REQUEST;
    }
    if (domain[0] != '\0' && !cyd_ha_valid_name(domain)) {
        set_err(err, err_cap, "invalid domain");
        return CYD_API_BAD_REQUEST;
    }
    cyd_ha_states_json(entity[0] != '\0' ? entity : NULL, domain[0] != '\0' ? domain : NULL, out, cap);
    return CYD_API_OK;
}

static cyd_api_result_t ha_call_call(const char *args, size_t len, char *out, size_t cap, char *err,
                                     size_t err_cap) {
    if (!cyd_ha_configured()) {
        set_err(err, err_cap, "home assistant is not configured");
        return CYD_API_UNAVAILABLE;
    }
    char domain[24];
    char service[CYD_SERVICE_LEN];
    if (!args_string(args, len, "domain", domain, sizeof(domain)) ||
        !args_string(args, len, "service", service, sizeof(service))) {
        set_err(err, err_cap, "domain and service are required");
        return CYD_API_BAD_REQUEST;
    }
    if (!cyd_ha_valid_name(domain)) {
        set_err(err, err_cap, "invalid domain");
        return CYD_API_BAD_REQUEST;
    }
    if (!cyd_ha_valid_name(service)) {
        set_err(err, err_cap, "invalid service");
        return CYD_API_BAD_REQUEST;
    }
    char entity[CYD_ENTITY_LEN] = "";
    args_string(args, len, "entity_id", entity, sizeof(entity));
    if (entity[0] != '\0' && !cyd_ha_valid_entity(entity)) {
        set_err(err, err_cap, "invalid entity_id");
        return CYD_API_BAD_REQUEST;
    }
    const char *data = NULL;
    size_t data_len = 0;
    char data_copy[256] = "";
    if (args_find(args, len, "data", &data, &data_len) && data_len < sizeof(data_copy)) {
        memcpy(data_copy, data, data_len);
        data_copy[data_len] = '\0';
    }
    const esp_err_t ha_result = cyd_ha_call(domain, service, entity[0] != '\0' ? entity : NULL,
                                            data_copy[0] != '\0' ? data_copy : NULL);
    if (ha_result == ESP_ERR_INVALID_ARG) {
        set_err(err, err_cap, "invalid home assistant argument");
        return CYD_API_BAD_REQUEST;
    }
    if (ha_result != ESP_OK) {
        set_err(err, err_cap, "home assistant call failed");
        return CYD_API_INTERNAL;
    }
    snprintf(out, cap, "{\"ok\":true}");
    return CYD_API_OK;
}

static cyd_api_result_t scenes_call(char *out, size_t cap, char *err, size_t err_cap) {
    if (!cyd_ha_configured()) {
        set_err(err, err_cap, "home assistant is not configured");
        return CYD_API_UNAVAILABLE;
    }
    cyd_ha_scenes_json(out, cap);
    return CYD_API_OK;
}

static cyd_api_result_t device_call(char *out, size_t cap, char *err, size_t err_cap) {
    const char *ip = cyd_wifi_ip_string();
    cyd_prompt_t prompt;
    const bool pending = cyd_prompt_snapshot(&prompt) && prompt.active;
    char pending_text[24] = "null";
    if (pending) snprintf(pending_text, sizeof(pending_text), "{\"id\":%lu}", (unsigned long)prompt.id);
    const int written = snprintf(
        out, cap,
        "{\"fw\":\"%s\",\"ip\":\"%s\",\"heap\":%u,\"freeBlock\":%u,\"wifi\":%s,\"ha\":%s,"
        "\"rev\":%lu,\"pendingPrompt\":%s}",
        CYD_FW_VERSION, ip != NULL ? ip : "", (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
        ip != NULL ? "true" : "false", cyd_ha_connected() ? "true" : "false",
        (unsigned long)cyd_model_rev(), pending_text);
    if (written <= 0 || (size_t)written >= cap) {
        set_err(err, err_cap, "response buffer too small");
        return CYD_API_INTERNAL;
    }
    return CYD_API_OK;
}

static cyd_api_result_t brightness_call(const char *args, size_t len, char *out, size_t cap,
                                        char *err, size_t err_cap) {
    long percent = -1;
    if (!args_int(args, len, "percent", &percent) || percent < 0 || percent > 100) {
        set_err(err, err_cap, "percent must be 0..100");
        return CYD_API_BAD_REQUEST;
    }
    cyd_display_backlight((uint8_t)percent);
    snprintf(out, cap, "{\"ok\":true}");
    return CYD_API_OK;
}

cyd_api_result_t cyd_api_call(const char *tool, const char *args, size_t len, char *out, size_t cap,
                              char *err, size_t err_cap) {
    if (err != NULL && err_cap > 0) err[0] = '\0';
    if (strcmp(tool, "screen_get") == 0) return screen_get(out, cap, err, err_cap);
    if (strcmp(tool, "screen_set") == 0) return screen_set(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "row_update") == 0) return row_update(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "alert") == 0) return alert_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "dismiss") == 0) return dismiss_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "ask") == 0) return ask_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "wait_for_answer") == 0) return wait_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "cancel_prompt") == 0) return cancel_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "events_get") == 0) return events_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "presence") == 0) return presence_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "ha_states") == 0) return ha_states_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "ha_call") == 0) return ha_call_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "ha_scenes") == 0) return scenes_call(out, cap, err, err_cap);
    if (strcmp(tool, "device_status") == 0) return device_call(out, cap, err, err_cap);
    if (strcmp(tool, "set_brightness") == 0) return brightness_call(args, len, out, cap, err, err_cap);
    set_err(err, err_cap, "unknown tool \"%s\"", tool);
    return CYD_API_BAD_REQUEST;
}
