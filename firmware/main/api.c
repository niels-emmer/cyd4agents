#include "api.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "app.h"
#include "args.h"
#include "board.h"
#include "clock.h"
#include "display/display.h"
#include "display_policy.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "events.h"
#include "entity.h"
#include "ha.h"
#include "json.h"
#include "model.h"
#include "net/wifi.h"
#include "screen_store.h"
#include "status/status.h"
#include "ui.h"

// cyd_ha_states_json() (firmware/main/net/ha.c) returns -2 when the bound-entity screen snapshot
// allocation fails; -1 stays the "a requested entity read failed" code. Same name/value as ha.c so
// the contract is obvious at both ends.
#define HA_STATES_ERR_OOM (-2)


static void set_err(char *err, size_t cap, const char *fmt, ...) {
    if (err == NULL || cap == 0) return;
    va_list args;
    va_start(args, fmt);
    vsnprintf(err, cap, fmt, args);
    va_end(args);
}

// Minimal JSON string escaping for values the device did not choose the shape of (a WiFi SSID).
static void json_escape_text(char *dst, size_t cap, const char *src) {
    size_t used = 0;
    if (cap == 0) return;
    for (const char *p = src != NULL ? src : ""; *p != '\0' && used + 2 < cap; p++) {
        const unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            dst[used++] = '\\';
            dst[used++] = (char)c;
        } else if (c < 0x20) {
            dst[used++] = ' ';
        } else {
            dst[used++] = (char)c;
        }
    }
    dst[used] = '\0';
}

// Serialises the screen into the caller's tool-result buffer instead of a second 4 KB allocation.
// At a fragmented ~7 KB largest block two concurrent 4 KB blocks do not fit, so a save that needed
// its own buffer could silently skip persistence even though the tool succeeded. Every mutating
// screen tool already holds a >= 4 KB result buffer when it reaches here, and the {rev} reply is
// written over the JSON afterwards.
static void persist_screen(char *buf, size_t cap) {
    if (!cyd_screen_store_ready() || buf == NULL || cap < 2) return;
    if (cyd_model_to_json(buf, cap)) {
        cyd_screen_store_save(buf, strlen(buf));
    }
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
    const uint32_t before = cyd_model_rev();
    const esp_err_t result = cyd_model_set_json(screen, screen_len, err, err_cap);
    if (result != ESP_OK) {
        return result == ESP_ERR_NO_MEM ? CYD_API_UNAVAILABLE : CYD_API_BAD_REQUEST;
    }
    // A document equal to the current one is a no-op: do not rewrite SPIFFS or rebuild the UI.
    if (cyd_model_rev() != before) {
        persist_screen(out, cap);
        cyd_ui_sync(false);
    }
    cyd_app_mark_agent_screen();
    snprintf(out, cap, "{\"rev\":%lu}", (unsigned long)cyd_model_rev());
    return CYD_API_OK;
}

// The small-body screen change: {title?,theme?,clear?,set?:[row],delete?:[id]}. One row is well under
// the ~975 bytes at which some HTTP clients switch to Transfer-Encoding: chunked, which
// esp_http_server answers with 501, so this is how such a client edits a screen at all. A document
// that changes nothing does not bump rev, rebuild the UI or rewrite SPIFFS.
static cyd_api_result_t screen_edit(const char *args, size_t len, char *out, size_t cap, char *err,
                                    size_t err_cap) {
    const uint32_t before = cyd_model_rev();
    const esp_err_t result = cyd_model_edit_json(args, len, err, err_cap);
    if (result != ESP_OK) {
        return result == ESP_ERR_NO_MEM ? CYD_API_UNAVAILABLE : CYD_API_BAD_REQUEST;
    }
    const uint32_t after = cyd_model_rev();
    const bool changed = after != before;
    if (changed) {
        persist_screen(out, cap);
        cyd_ui_sync(false);
    }
    cyd_app_mark_agent_screen();
    snprintf(out, cap, "{\"rev\":%lu,\"changed\":%s,\"rows\":%d}", (unsigned long)after,
             changed ? "true" : "false", cyd_model_row_count());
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
    persist_screen(out, cap);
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
    // Optional `at` (UTC epoch seconds): schedule the banner for later instead of holding a call.
    // The wall clock must be synced to mean anything; a time already due shows immediately; a time
    // more than 24 h ahead is refused (the device is not a long-range scheduler).
    uint32_t at_epoch = 0;
    long at = 0;
    if (args_int(args, len, "at", &at)) {
        if (at < 0) {
            set_err(err, err_cap, "at must be a UTC epoch in seconds");
            return CYD_API_BAD_REQUEST;
        }
        const uint32_t now = cyd_clock_epoch();
        if (now == 0) {
            set_err(err, err_cap, "at requires a synchronised clock");
            return CYD_API_BAD_REQUEST;
        }
        if (at > now) {
            if ((long long)at - (long long)now > 24 * 3600) {
                set_err(err, err_cap, "at is too far ahead (max 24 h)");
                return CYD_API_BAD_REQUEST;
            }
            at_epoch = (uint32_t)at;
        }
    }
    const uint32_t id = cyd_alerts_add_at(agent, title, body, cyd_tone_parse(tone), sticky,
                                          (uint32_t)timeout, at_epoch);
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
    long since = 0;
    args_int(args, len, "since", &since);
    if (after < 0) after = 0;
    if (since < 0) since = 0;
    uint32_t next = 0;
    if (!cyd_events_to_json((uint32_t)after, (uint32_t)since, out, cap, &next)) {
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
    cyd_status_note_agent_call();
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
    const int count = cyd_ha_states_json(entity[0] != '\0' ? entity : NULL,
                                         domain[0] != '\0' ? domain : NULL, out, cap);
    if (count == HA_STATES_ERR_OOM) {
        // The ~5.8 KB bound-screen snapshot could not be allocated even though the heap guard
        // admitted the tool. Report it as a memory refusal (M8), not as a valid empty array that an
        // agent would read as "no bound entities".
        cyd_status_note_error();
        set_err(err, err_cap, "out of memory reading bound entities");
        return CYD_API_UNAVAILABLE;
    }
    if (count < 0) {
        // A direct read failed (unreachable, timeout, non-2xx or unparsable body): a clean 503
        // rather than a misleading empty array, and a red LED until a read succeeds again.
        cyd_status_note_error();
        set_err(err, err_cap, "home assistant unreachable or returned an invalid response");
        return CYD_API_UNAVAILABLE;
    }
    cyd_status_clear_error();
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
        // Connectivity/HTTP failure (refused, timeout, non-2xx, no memory): 503, not 500.
        cyd_status_note_error();
        set_err(err, err_cap, "home assistant call failed");
        return CYD_API_UNAVAILABLE;
    }
    cyd_status_clear_error();
    snprintf(out, cap, "{\"ok\":true}");
    return CYD_API_OK;
}

static cyd_api_result_t scenes_call(char *out, size_t cap, char *err, size_t err_cap) {
    if (!cyd_ha_configured()) {
        set_err(err, err_cap, "home assistant is not configured");
        return CYD_API_UNAVAILABLE;
    }
    // Every scene HA knows about, read through a fixed server-side template. A failure is a clean
    // 503, not an empty list, so "no scenes" is never confused with "HA unreachable".
    if (cyd_ha_scenes_json(out, cap) < 0) {
        cyd_status_note_error();
        set_err(err, err_cap, "home assistant unreachable or returned an invalid response");
        return CYD_API_UNAVAILABLE;
    }
    cyd_status_clear_error();
    return CYD_API_OK;
}

// Every entity HA knows in one whitelisted domain. Same fixed-template shape as ha_scenes, but the
// domain is looked up in a compile-time table, so no caller text is interpolated (D15's rule holds).
static cyd_api_result_t ha_entities_call(const char *args, size_t len, char *out, size_t cap,
                                         char *err, size_t err_cap) {
    if (!cyd_ha_configured()) {
        set_err(err, err_cap, "home assistant is not configured");
        return CYD_API_UNAVAILABLE;
    }
    char domain[24];
    if (!args_string(args, len, "domain", domain, sizeof(domain)) || domain[0] == '\0') {
        set_err(err, err_cap, "domain is required");
        return CYD_API_BAD_REQUEST;
    }
    if (!cyd_ha_entity_domain_allowed(domain)) {
        set_err(err, err_cap,
                "unsupported domain (light, switch, fan, cover, lock, media_player, vacuum, scene, "
                "select, input_select, number, input_number)");
        return CYD_API_BAD_REQUEST;
    }
    long limit = 48;
    args_int(args, len, "limit", &limit);
    if (limit < 1) limit = 1;
    if (limit > 48) limit = 48;
    if (cyd_ha_entities_json(domain, (int)limit, out, cap) < 0) {
        cyd_status_note_error();
        set_err(err, err_cap, "home assistant unreachable or returned an invalid response");
        return CYD_API_UNAVAILABLE;
    }
    cyd_status_clear_error();
    return CYD_API_OK;
}

// The HA endpoint is agent-configurable, but the long-lived token is write-only: it is accepted,
// stored in NVS and never returned, echoed in an error, or logged (I9). The `url` is validated by
// ha.c (plain http:// on the LAN) before it is stored, so it is safe to echo back here.
static void write_ha_config(char *out, size_t cap) {
    const cyd_ha_config_t config = cyd_ha_config_get();
    snprintf(out, cap, "{\"url\":\"%s\",\"configured\":%s,\"hasToken\":%s}", config.url,
             config.configured ? "true" : "false", config.has_token ? "true" : "false");
}

static cyd_api_result_t ha_config_get_call(char *out, size_t cap, char *err, size_t err_cap) {
    write_ha_config(out, cap);
    return CYD_API_OK;
}

static bool optional_arg_string(const char *args, size_t len, const char *key, char *out, size_t cap,
                                bool *present) {
    const char *raw = NULL;
    size_t span = 0;
    *present = args_find(args, len, key, &raw, &span);
    if (!*present) {
        if (cap > 0) out[0] = '\0';
        return true;
    }
    // A value longer than `cap` is truncated by args_string; callers pass a buffer larger than the
    // field's own limit so truncation can never turn an over-long secret into a shorter "valid" one.
    return args_string(args, len, key, out, cap);
}

static cyd_api_result_t ha_config_set_call(const char *args, size_t len, char *out, size_t cap,
                                           char *err, size_t err_cap) {
    // Both buffers are larger than ha.c's limits (97 / 513) so a too-long value is rejected by
    // cyd_ha_config_set's validation instead of being silently truncated here.
    char url[600];
    char token[600];
    bool has_url = false;
    bool has_token = false;
    if (!optional_arg_string(args, len, "url", url, sizeof(url), &has_url) ||
        !optional_arg_string(args, len, "token", token, sizeof(token), &has_token)) {
        set_err(err, err_cap, "url and token must be strings");
        return CYD_API_BAD_REQUEST;
    }
    if (!has_url && !has_token) {
        set_err(err, err_cap, "url or token is required");
        return CYD_API_BAD_REQUEST;
    }
    const cyd_ha_config_result_t result =
        cyd_ha_config_set(has_url ? url : NULL, has_token ? token : NULL);
    // Never copy result.error wholesale if it could contain the token: ha.c's messages are
    // fixed strings that name only the field, never the value.
    if (!result.ok) {
        set_err(err, err_cap, "%s", result.error[0] != '\0' ? result.error : "invalid configuration");
        return CYD_API_BAD_REQUEST;
    }
    write_ha_config(out, cap);
    return CYD_API_OK;
}

// --- help ----------------------------------------------------------------------------------------
//
// A compact, accurate usage guide in the tool result itself, so an agent that only knows the URL and
// token can operate without reading the repository. Kept as static strings; the guide deliberately
// contains no double quotes so it needs no escaping beyond newlines.
static const char HELP_SCREEN[] =
    "Screen: screen_get returns {rev,title,theme,rows[]}. screen_set replaces it: "
    "screen_set {screen:{title?,theme?,rows:[...]}}. theme is the visual preset: slate (default), "
    "paper or contrast. screen_edit is the small-body form: "
    "screen_edit {title?,theme?,clear?,set?:[row],delete?:[id]} inserts or replaces rows by id and "
    "deletes by id without re-sending the document (clear:true empties the rows); it returns "
    "{rev,changed,rows}. row_update patches one row in place: "
    "row_update {id,value|on|tone|label}. The device owns rev; a returned document can be edited and "
    "posted back.";

static const char HELP_ROWS[] =
    "Rows: 12 types, at most 8 per screen, ordered top to bottom. Common: id is a lowercase slug "
    "[a-z0-9][a-z0-9-]{0,31}, unique, omitted only for divider (a divider has no id); label<=24, "
    "value<=24, unit<=9, entity<=63; tone ok|warn|err|muted. One line per type: "
    "name | fields | what a tap does.\\n"
    "status | id,label,value,unit?,tone?,entity?,attr? | a label/value line with a tone dot; with "
    "entity the poller keeps value current from the entity state (attr is accepted but ignored by "
    "the poller); a tap emits an event.\\n"
    "action | id,label,action | a button; a tap runs the action (kinds: section actions) and emits "
    "an event.\\n"
    "toggle | id,label,on,entity,service? | a switch; a tap calls the entity with service (default "
    "homeassistant.toggle) and emits an event.\\n"
    "stepper | id,label,value,min,max,step,unit?,entity,service,field | -/+ step the value by step "
    "and clamp it to min..max, call the service with {field:value}, emit an event.\\n"
    "divider | no id, no fields | a visual separator; nothing to tap.\\n"
    "climate | id,label,entity (climate.*),current_value?,current_unit?,target_value?,unit?,min?,"
    "max?,step? | a whole-row tap opens the thermostat sheet; Apply clamps the target to "
    "min/max/step and calls climate.set_temperature optimistically (the poller reconciles); the "
    "poller fills current/target/range, defaulting to 5-30 step 0.5 until the first poll.\\n"
    "multi_status | id,label,items[1-3] of {label,value?,entity?,attr?,unit?,tone?} | up to 3 "
    "cells (2-3 reads best), item label<=16 above the value, thin dividers; an item with entity is "
    "polled (attr, else the state), an item without one shows its static value; no tap.\\n"
    "scene_bar | id,label,items[1-4] of {label<=10,entity (scene.*)} | up to 4 scene buttons (3-4 "
    "reads best); a tap runs scene.turn_on with pressed feedback and a toast if HA fails; no "
    "runtime state.\\n"
    "entity | id,label,entity,domain?,options?,min?,max?,step? | a generic HA control: label, the "
    "live state and an arrow; a tap opens a domain sheet (light/switch/fan On/Off, cover "
    "Open/Stop/Close, lock Lock/Unlock, media_player Play-Pause/Next/Previous, vacuum "
    "Start/Pause/Dock, scene Activate, select/input_select one button per option<=4, "
    "number/input_number a min/max/step stepper). The poller keeps the state current; every sheet "
    "action is optimistic and queued, so the UI never waits on HA. Domains: light, switch, fan, "
    "cover, lock, media_player, vacuum, scene, select, input_select, number, input_number (climate "
    "keeps its own row); domain is inferred from the prefix.\\n"
    "timer | id,label,seconds (1..86400) | a countdown shown as M:SS (H:MM:SS from an hour); a tap "
    "opens a sheet with Start, Pause and Reset; it ticks once a second, and completion shows a "
    "Timer done alert and appends a timer_done event; running state is RAM-only (a reboot returns it "
    "to idle at its full duration).\\n"
    "clock | id,label?,showDate? | local HH:MM from SNTP plus the display policy UTC offset, with a "
    "short date line (for example Sat 26 Dec) when showDate is true (the default); shows --:-- "
    "while the clock is unsynced; no tap.\\n"
    "message | id,sender,text (value is a text alias) | a chat-like two-line card, sender<=16 in "
    "the accent colour, text<=120; a whole-row tap opens a detail sheet with sender, device-set "
    "UTC timestamp (ts; SNTP, omitted while unsynced) and the full scrollable text plus a close "
    "icon; row_update {id,value} (value<=24) replaces the text in place and re-stamps, no rebuild, "
    "no height change (use screen_edit set for a longer note).\\n"
    "Title<=32; screen document<=3072 bytes, request body<=4096; theme slate|paper|contrast; "
    "screen_set has the exact schema.";

static const char HELP_ACTIONS[] =
    "Action kinds: {kind:'ha',domain,service,entity}; {kind:'ha_scene',entity}; "
    "{kind:'ha_event',event,data?}; {kind:'event',event,data?}; {kind:'none'} (an action row still "
    "needs a real action). Event data<=40 chars. ha_event fires a Home Assistant event (POST "
    "/api/events/<event>, event [a-z0-9_]+, data as its string payload) so an HA automation can "
    "react or wake an agent when the human taps the button. A tap runs the action and appends to "
    "the event ring.";

static const char HELP_TOOLS[] =
    "Tools (21): screen_get, screen_set, screen_edit, row_update, alert, dismiss, ask, "
    "wait_for_answer, cancel_prompt, events_get, presence, ha_states, ha_call, ha_scenes, "
    "ha_entities, ha_config_get, ha_config_set, device_status, set_brightness, display_config, "
    "help. display_config reads/sets quiet hours (local HH:MM window, quietBrightness, tzOffsetMin, "
    "optional themeSchedule) in NVS. ha_scenes "
    "lists all Home "
    "Assistant scenes. ha_entities {domain} lists every entity in one entity-row domain, with its "
    "live state, so you can find ids for entity rows. Use screen_edit for a small screen change (a "
    "client that chunks a large POST "
    "gets 501). Use ask for a human decision (it blocks "
    "<=25 s and returns the tap in the same call); use events_get with afterSeq as a cursor "
    "(0=oldest, newest 64 events persist across reboots; pass since as UTC epoch seconds to catch up "
    "on human activity while you were away, and follow more:true with afterSeq=nextSeq); use "
    "presence to show what you are doing. alert accepts at (UTC epoch seconds, <=24 h ahead, needs a "
    "synced clock) to schedule a banner; a timer row completes with a timer_done event.";

static const char HELP_CLIENT[] =
    "Connect: POST http://<ip>/mcp, JSON-RPC 2.0, protocol 2025-06-18, stateless, no SSE; GET /mcp "
    "is 405. Claude Code: claude mcp add --transport http cyd4agents http://<ip>/mcp --header "
    "'Authorization: Bearer <token>'. Stdio-only clients: npx mcp-remote http://<ip>/mcp --header "
    "'Authorization: Bearer <token>'. Set the client HTTP timeout to >=30 s because ask can block. "
    "The server does not accept Transfer-Encoding: chunked (it answers 501), so a client that "
    "switches to chunked bodies above roughly 975 bytes cannot post a whole screen: keep bodies "
    "small or use screen_edit.";

static const char HELP_AUTH[] =
    "Auth: every route except GET /health, GET / and GET /.well-known/mcp.json needs "
    "Authorization: Bearer <token>. The token is provisioned over serial (CYDTOKEN) and lives only "
    "in NVS. HA credentials are set with ha_config_set or serial CYDHA and are never returned.";

static const char HELP_ALL[] =
    "cyd4agents usage guide\\n"
    "Screen: screen_get returns {rev,title,theme,rows[]}. screen_set replaces it: "
    "screen_set {screen:{title?,theme?,rows:[...]}}. theme is slate (default), paper or contrast. "
    "screen_edit is the small-body form: "
    "screen_edit {title?,theme?,clear?,set?:[row],delete?:[id]} inserts or replaces rows by id and "
    "deletes by id (clear:true empties the rows), returns {rev,changed,rows}. row_update patches one "
    "row in place: "
    "row_update {id,value|on|tone|label}. The device owns rev.\\n"
    "Rows: at most 8. title<=32, label<=24, item label<=16, scene label<=10, sender<=16, "
    "text<=120, value<=24, unit<=9, entity<=63; id is a lowercase slug "
    "[a-z0-9][a-z0-9-]{0,31}, unique, omitted only for divider. Types: status "
    "{id,label,value,unit?,tone?,entity?,attr?}; action {id,label,action}; toggle "
    "{id,label,on,entity,service?}; stepper {id,label,value,min,max,step,unit?,entity,service,field}; "
    "divider {}; climate {id,label,entity (climate.*), current_value?,current_unit?,target_value?,"
    "unit?,min?,max?,step?}; multi_status {id,label,items[1-3]}; scene_bar {id,label,"
    "items[1-4] of scene.*}; message {id,sender,text} (tap opens the full text); timer "
    "{id,label,seconds} (tap opens Start/Pause/Reset, completes with a timer_done event); clock "
    "{id,label?,showDate?} (local HH:MM from SNTP + tzOffsetMin); entity "
    "{id,label,entity,domain?,options?,"
    "min?,max?,step?} (a generic HA control whose tap opens a domain sheet: light/switch/fan, "
    "cover, lock, media_player, vacuum, scene, select/input_select, number/input_number). Tones: "
    "ok|warn|err|muted. Every row type in "
    "full, with its fields, limits and what a tap does: help section=rows.\\n"
    "Action kinds: {kind:'ha',domain,service,entity}; {kind:'ha_scene',entity}; "
    "{kind:'ha_event',event,data?} (fires an HA event POST /api/events/<event>); "
    "{kind:'event',event,data?}; {kind:'none'}. Event data<=40 chars.\\n"
    "Limits: 8 rows, screen<=3072 bytes, request<=4096 bytes, one pending prompt (5 min), blocking "
    "calls<=25000 ms, alert at is <=24 h ahead (a past at shows now) and needs a synced clock, timer "
    "seconds 1..86400 "
    "(runtime state RAM-only), event history 64 entries persisted (durable across reboot; each event "
    "has ts "
    "(ms since boot) and at (UTC epoch, omitted while the clock is unsynced); call again with "
    "afterSeq=nextSeq while more is true; dropped counts evicted entries).\\n"
    "Tools (21): screen_get, screen_set, screen_edit, row_update, alert, dismiss, ask, "
    "wait_for_answer, cancel_prompt, events_get, presence, ha_states, ha_call, ha_scenes, "
    "ha_entities, ha_config_get, ha_config_set, device_status, set_brightness, display_config, "
    "help. display_config reads/sets quiet hours (local HH:MM window, quietBrightness, tzOffsetMin, "
    "optional themeSchedule) in NVS. ha_scenes "
    "lists all Home "
    "Assistant scenes.\\n"
    "Connect: POST http://<ip>/mcp, JSON-RPC 2.0, protocol 2025-06-18, stateless, no SSE; GET /mcp "
    "is 405. Claude Code: claude mcp add --transport http cyd4agents http://<ip>/mcp --header "
    "'Authorization: Bearer <token>'. Stdio-only: npx mcp-remote http://<ip>/mcp --header "
    "'Authorization: Bearer <token>'. Client HTTP timeout >=30 s (ask blocks). Chunked request "
    "bodies are refused (501): keep a body under ~975 bytes or use screen_edit.\\n"
    "Auth: every route except GET /health, GET / and GET /.well-known/mcp.json needs "
    "Authorization: Bearer <token>. Discovery: GET /.well-known/mcp.json.";

static cyd_api_result_t help_call(const char *args, size_t len, char *out, size_t cap) {
    char requested[16] = "all";
    args_string(args, len, "section", requested, sizeof(requested));
    const char *section = "all";
    const char *guide = HELP_ALL;
    if (strcmp(requested, "screen") == 0) {
        section = "screen";
        guide = HELP_SCREEN;
    } else if (strcmp(requested, "rows") == 0) {
        section = "rows";
        guide = HELP_ROWS;
    } else if (strcmp(requested, "actions") == 0) {
        section = "actions";
        guide = HELP_ACTIONS;
    } else if (strcmp(requested, "tools") == 0) {
        section = "tools";
        guide = HELP_TOOLS;
    } else if (strcmp(requested, "client") == 0) {
        section = "client";
        guide = HELP_CLIENT;
    } else if (strcmp(requested, "auth") == 0) {
        section = "auth";
        guide = HELP_AUTH;
    }
    const int written = snprintf(out, cap, "{\"section\":\"%s\",\"guide\":\"%s\"}", section, guide);
    if (written <= 0 || (size_t)written >= cap) {
        return CYD_API_INTERNAL;
    }
    return CYD_API_OK;
}

static cyd_api_result_t device_call(char *out, size_t cap, char *err, size_t err_cap) {
    const char *ip = cyd_wifi_ip_string();
    char ssid[96];
    json_escape_text(ssid, sizeof(ssid), cyd_wifi_ssid());
    const cyd_ha_config_t ha_config = cyd_ha_config_get();
    const uint32_t uptime_sec = (uint32_t)(esp_timer_get_time() / 1000000LL);
    cyd_prompt_t prompt;
    const bool pending = cyd_prompt_snapshot(&prompt) && prompt.active;
    char pending_text[24] = "null";
    if (pending) snprintf(pending_text, sizeof(pending_text), "{\"id\":%lu}", (unsigned long)prompt.id);
    // Wall clock: `time` is UTC epoch seconds, 0 while SNTP has not synced (`synced:false`); the
    // clock row and quiet-hours policy use the same time with `tzOffsetMin` applied.
    const uint32_t now = cyd_clock_epoch();
    const int tz_offset = (int)cyd_display_policy_get().tz_offset_min;
    const int written = snprintf(
        out, cap,
        "{\"fw\":\"%s\",\"ip\":\"%s\",\"hostname\":\"%s\",\"ssid\":\"%s\",\"uptimeSec\":%lu,"
        "\"heap\":%u,\"freeBlock\":%u,\"wifi\":%s,\"ha\":%s,\"haUrl\":\"%s\","
        "\"rev\":%lu,\"pendingPrompt\":%s,\"time\":%lu,\"synced\":%s,\"tzOffsetMin\":%d}",
        CYD_FW_VERSION, ip != NULL ? ip : "", cyd_wifi_hostname(), ssid, (unsigned long)uptime_sec,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT),
        ip != NULL ? "true" : "false", cyd_ha_connected() ? "true" : "false", ha_config.url,
        (unsigned long)cyd_model_rev(), pending_text, (unsigned long)now,
        now != 0 ? "true" : "false", tz_offset);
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
    // Keep the display policy's cached user brightness current so the next quiet-hours tick
    // restores the new value rather than the old one.
    cyd_display_policy_note_brightness((uint8_t)percent);
    snprintf(out, cap, "{\"ok\":true}");
    return CYD_API_OK;
}

// --- display policy (quiet hours + day/night theme) ----------------------------------------------
static bool theme_name_valid(const char *text) {
    return text != NULL && (strcmp(text, "slate") == 0 || strcmp(text, "paper") == 0 ||
                            strcmp(text, "contrast") == 0);
}

static void write_display_config(char *out, size_t cap, const cyd_display_policy_t *policy) {
    char from[8];
    char to[8];
    cyd_policy_format_hhmm(policy->quiet_from_min, from, sizeof(from));
    cyd_policy_format_hhmm(policy->quiet_to_min, to, sizeof(to));
    snprintf(out, cap,
             "{\"tzOffsetMin\":%d,\"quiet\":%s,\"quietFrom\":\"%s\",\"quietTo\":\"%s\","
             "\"quietBrightness\":%u,\"themeSchedule\":%s,\"dayTheme\":\"%s\","
             "\"nightTheme\":\"%s\"}",
             (int)policy->tz_offset_min, policy->quiet_enabled ? "true" : "false", from, to,
             (unsigned)policy->quiet_brightness, policy->theme_schedule ? "true" : "false",
             cyd_theme_name(policy->day_theme), cyd_theme_name(policy->night_theme));
}

// display_config {tzOffsetMin?, quiet?, quietFrom?, quietTo?, quietBrightness?, themeSchedule?,
// dayTheme?, nightTheme?}: empty arguments read the persisted policy; any field sets it and the
// resulting policy is returned. This is device configuration, so it is meant for human intent.
static cyd_api_result_t display_config_call(const char *args, size_t len, char *out, size_t cap,
                                            char *err, size_t err_cap) {
    cyd_display_policy_t policy = cyd_display_policy_get();
    bool any = false;
    // Presence is checked separately from parsing: a field that is present with the wrong type is
    // a 400, never a silent no-op that reports the unchanged policy as success.
    if (args_has(args, len, "tzOffsetMin")) {
        long tz = 0;
        if (!args_int(args, len, "tzOffsetMin", &tz)) {
            set_err(err, err_cap, "tzOffsetMin must be an integer");
            return CYD_API_BAD_REQUEST;
        }
        if (tz < CYD_POLICY_TZ_MIN || tz > CYD_POLICY_TZ_MAX) {
            set_err(err, err_cap, "tzOffsetMin must be -720..840");
            return CYD_API_BAD_REQUEST;
        }
        policy.tz_offset_min = (int16_t)tz;
        any = true;
    }
    if (args_has(args, len, "quiet")) {
        bool quiet = false;
        if (!args_bool(args, len, "quiet", &quiet)) {
            set_err(err, err_cap, "quiet must be true or false");
            return CYD_API_BAD_REQUEST;
        }
        // Enabling without a window keeps the stored window (the 22:00-07:00 default on a fresh
        // device); the echoed policy shows which window is now active.
        policy.quiet_enabled = quiet;
        any = true;
    }
    const bool has_from = args_has(args, len, "quietFrom");
    const bool has_to = args_has(args, len, "quietTo");
    if (has_from != has_to) {
        set_err(err, err_cap, "quietFrom and quietTo must be given together");
        return CYD_API_BAD_REQUEST;
    }
    if (has_from) {
        char from[12] = "";
        char to[12] = "";
        if (!args_string(args, len, "quietFrom", from, sizeof(from)) ||
            !args_string(args, len, "quietTo", to, sizeof(to))) {
            set_err(err, err_cap, "quietFrom and quietTo must be strings");
            return CYD_API_BAD_REQUEST;
        }
        uint16_t from_min = 0;
        uint16_t to_min = 0;
        if (!cyd_policy_parse_hhmm(from, &from_min) || !cyd_policy_parse_hhmm(to, &to_min)) {
            set_err(err, err_cap, "quietFrom and quietTo must be HH:MM (00:00..23:59)");
            return CYD_API_BAD_REQUEST;
        }
        if (from_min == to_min) {
            set_err(err, err_cap, "quietFrom and quietTo must differ");
            return CYD_API_BAD_REQUEST;
        }
        policy.quiet_enabled = true;
        policy.quiet_from_min = from_min;
        policy.quiet_to_min = to_min;
        any = true;
    }
    if (args_has(args, len, "quietBrightness")) {
        long quiet_bright = 0;
        if (!args_int(args, len, "quietBrightness", &quiet_bright)) {
            set_err(err, err_cap, "quietBrightness must be an integer");
            return CYD_API_BAD_REQUEST;
        }
        if (quiet_bright < 0 || quiet_bright > 100) {
            set_err(err, err_cap, "quietBrightness must be 0..100");
            return CYD_API_BAD_REQUEST;
        }
        policy.quiet_brightness = (uint8_t)quiet_bright;
        any = true;
    }
    if (args_has(args, len, "dayTheme")) {
        char theme[16] = "";
        if (!args_string(args, len, "dayTheme", theme, sizeof(theme)) ||
            !theme_name_valid(theme)) {
            set_err(err, err_cap, "dayTheme must be slate, paper or contrast");
            return CYD_API_BAD_REQUEST;
        }
        policy.day_theme = cyd_theme_parse(theme);
        any = true;
    }
    if (args_has(args, len, "nightTheme")) {
        char theme[16] = "";
        if (!args_string(args, len, "nightTheme", theme, sizeof(theme)) ||
            !theme_name_valid(theme)) {
            set_err(err, err_cap, "nightTheme must be slate, paper or contrast");
            return CYD_API_BAD_REQUEST;
        }
        policy.night_theme = cyd_theme_parse(theme);
        any = true;
    }
    if (args_has(args, len, "themeSchedule")) {
        bool schedule = false;
        if (!args_bool(args, len, "themeSchedule", &schedule)) {
            set_err(err, err_cap, "themeSchedule must be true or false");
            return CYD_API_BAD_REQUEST;
        }
        policy.theme_schedule = schedule;
        any = true;
    }
    if (any && !cyd_display_policy_set(&policy, err, err_cap)) {
        return CYD_API_BAD_REQUEST;
    }
    write_display_config(out, cap, &policy);
    return CYD_API_OK;
}

// Tools that allocate a response/screen copy or issue an HA HTTP request. Kept in one place so the
// MCP surface (via mcp.c) and the REST mirror (via httpd.c) gate identically; a new heavy tool must
// be added here or it will bypass the heap guard.
bool cyd_tool_is_heavy(const char *tool) {
    return strcmp(tool, "screen_set") == 0 || strcmp(tool, "screen_edit") == 0 ||
           strcmp(tool, "row_update") == 0 || strcmp(tool, "ha_states") == 0 ||
           strcmp(tool, "ha_call") == 0 || strcmp(tool, "ha_scenes") == 0 ||
           strcmp(tool, "ha_entities") == 0 || strcmp(tool, "ha_config_set") == 0 ||
           strcmp(tool, "display_config") == 0;
}

// The JSON-RPC body is NUL-terminated by the transport. The tool name appears as a quoted string
// whichever whitespace the client used, so a quoted-name scan finds a heavy tools/call without a
// second full parse. A false positive only runs the guard, which is harmless.
bool cyd_body_calls_heavy_tool(const char *body) {
    static const char *const names[] = {"screen_set", "screen_edit",   "row_update",
                                        "ha_states",  "ha_call",      "ha_scenes",
                                        "ha_entities","ha_config_set","display_config"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        char pattern[24];
        snprintf(pattern, sizeof(pattern), "\"%s\"", names[i]);
        if (strstr(body, pattern) != NULL) {
            return true;
        }
    }
    return false;
}

cyd_api_result_t cyd_api_call(const char *tool, const char *args, size_t len, char *out, size_t cap,
                              char *err, size_t err_cap) {
    if (err != NULL && err_cap > 0) err[0] = '\0';
    if (strcmp(tool, "screen_get") == 0) return screen_get(out, cap, err, err_cap);
    if (strcmp(tool, "screen_set") == 0) return screen_set(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "screen_edit") == 0) return screen_edit(args, len, out, cap, err, err_cap);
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
    if (strcmp(tool, "ha_entities") == 0)
        return ha_entities_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "ha_config_get") == 0) return ha_config_get_call(out, cap, err, err_cap);
    if (strcmp(tool, "ha_config_set") == 0)
        return ha_config_set_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "device_status") == 0) return device_call(out, cap, err, err_cap);
    if (strcmp(tool, "help") == 0) return help_call(args, len, out, cap);
    if (strcmp(tool, "set_brightness") == 0) return brightness_call(args, len, out, cap, err, err_cap);
    if (strcmp(tool, "display_config") == 0)
        return display_config_call(args, len, out, cap, err, err_cap);
    set_err(err, err_cap, "unknown tool \"%s\"", tool);
    return CYD_API_BAD_REQUEST;
}
