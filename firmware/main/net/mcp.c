#include "mcp.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api.h"
#include "args.h"
#include "board.h"
#include "esp_log.h"
#include "json.h"
#include "status/status.h"

static const char *TAG = "mcp";

#define MCP_PROTOCOL "2025-06-18"

static const char TOOLS_JSON[] =
    "{\"tools\":[{\"name\":\"screen_get\",\"description\":\"Return the device's current screen as {rev,title,theme,"
    "rows[]}. Call this before editing an existing screen: the row ids it returns are the ids row_update accepts.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}},"
    "{\"name\":\"screen_set\",\"description\":\"Replace the entire screen (device owns rev). Pass {screen:{title,"
    "rows:[...]}}. Up to 8 rows; each needs a unique id (lowercase slug,"
    " omitted only for divider) and a type; every non-divider row except message needs a label. Row types: status (label,value,"
    "unit?,tone?,entity?,attr?), action (label,action), toggle (label,on,entity,service?), stepper (label,value,min,"
    "max,step,unit?,entity,service,field), divider, climate (label,entity=climate.*; the poller fills "
    "current_value/current_unit/target_value/unit/min/max/step), multi_status (label,items[1-3] of "
    "{label,value?,entity?,attr?,unit?,tone?}; entity/attr values are polled), scene_bar (label,items[1-4] "
    "of {label<=10,entity=scene.*}) and message (sender<=16,text<=120; value is a text alias). theme is "
    "the visual preset: slate (default, dark), paper"
    " (light) or contrast (black, larger type). Values are text/numbers,"
    " never pixels/colours/coordinates. Returns {rev}; re-posting the same document is a no-op. "
    "Prefer row_update to change one value without a rebuild.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"screen\"],\"additionalProperties\":false,"
    "\"properties\":{\"screen\":{\"type\":\"object\",\"required\":[\"rows\"],\"additionalProperties\":false,"
    "\"properties\":{\"title\":{\"type\":\"string\",\"maxLength\":32,"
    "\"description\":\"Screen title; omit to leave blank.\"},"
    "\"theme\":{\"type\":\"string\",\"enum\":[\"slate\",\"paper\",\"contrast\"],\"default\":\"slate\","
    "\"description\":\"Visual preset applied by screen_set and persisted with the screen.\"},"
    "\"rows\":{\"type\":\"array\",\"maxItems\":8,"
    "\"description\":\"Ordered top-to-bottom rows (1-8).\",\"items\":{\"type\":\"object\",\"required\":[\"type\"],"
    "\"additionalProperties\":false,\"properties\":{\"id\":{\"type\":\"string\",\"pattern\":\"^[a-z0-9][a-z0-9-]{0,"
    "31}$\",\"description\":\"Unique row id. Required for every type except divider.\"},"
    "\"type\":{\"type\":\"string\",\"enum\":[\"status\",\"action\",\"toggle\",\"stepper\",\"divider\",\"climate\","
    "\"multi_status\",\"scene_bar\",\"message\"]},"
    "\"label\":{\"type\":\"string\",\"maxLength\":24,\"description\":\"Row label. Required except divider and "
    "message; scene_bar item labels are <=10.\"},"
    "\"value\":{\"anyOf\":[{\"type\":\"string\",\"maxLength\":24},{\"type\":\"number\"}],"
    "\"description\":\"Displayed value (status), current value (stepper), static item value, or message text alias.\"},"
    "\"unit\":{\"type\":\"string\","
    "\"maxLength\":9},\"tone\":{\"type\":\"string\",\"enum\":[\"ok\",\"warn\",\"err\",\"muted\"]},"
    "\"entity\":{\"type\":\"string\",\"maxLength\":63,\"description\":\"Home Assistant entity,"
    " e.g. sensor.living_temperature; climate needs climate.* and scene items need scene.*.\"},\"attr\":{\"type\":\"string\",\"maxLength\":24,"
    "\"description\":\"Entity attribute a multi_status item (or status row) follows; [a-z0-9_]+.\"},"
    "\"on\":{\"type\":\"boolean\","
    "\"description\":\"Toggle state.\"},\"min\":{\"type\":\"number\",\"description\":\"Stepper/climate minimum.\"},"
    "\"max\":{\"type\":\"number\",\"description\":\"Stepper/climate maximum.\"},\"step\":{\"type\":\"number\","
    "\"description\":\"Stepper/climate increment (>0).\"},\"service\":{\"type\":\"string\",\"maxLength\":32,"
    "\"description\":\"Stepper service, e.g. climate.set_temperature.\"},\"field\":{\"type\":\"string\","
    "\"maxLength\":24,\"description\":\"Stepper service data field, e.g. temperature.\"},"
    "\"current_value\":{\"type\":\"number\",\"description\":\"Climate: current temperature (poller-filled).\"},"
    "\"current_unit\":{\"type\":\"string\",\"maxLength\":9,\"description\":\"Climate: current temperature unit.\"},"
    "\"target_value\":{\"type\":\"number\",\"description\":\"Climate: target temperature (poller-filled).\"},"
    "\"sender\":{\"type\":\"string\",\"maxLength\":16,\"description\":\"Message sender.\"},"
    "\"text\":{\"type\":\"string\",\"maxLength\":120,\"description\":\"Message body (2-line render).\"},"
    "\"items\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":4,\"description\":\"multi_status (max 3) or "
    "scene_bar (max 4) cells.\",\"items\":{\"type\":\"object\",\"required\":[\"label\"],"
    "\"additionalProperties\":false,\"properties\":{\"label\":{\"type\":\"string\",\"maxLength\":16},"
    "\"value\":{\"anyOf\":[{\"type\":\"string\",\"maxLength\":24},{\"type\":\"number\"}]},"
    "\"unit\":{\"type\":\"string\",\"maxLength\":9},\"entity\":{\"type\":\"string\",\"maxLength\":63},"
    "\"attr\":{\"type\":\"string\",\"maxLength\":24},\"tone\":{\"type\":\"string\","
    "\"enum\":[\"ok\",\"warn\",\"err\",\"muted\"]}}}},"
    "\"action\":{\"type\":\"object\",\"required\":[\"kind\"],\"additionalProperties\":false,"
    "\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"ha\",\"ha_scene\",\"event\",\"none\"]},"
    "\"domain\":{\"type\":\"string\",\"maxLength\":19,\"description\":\"ha only, e.g. light.\"},"
    "\"service\":{\"type\":\"string\",\"maxLength\":32,\"description\":\"ha only, e.g. toggle.\"},"
    "\"entity\":{\"type\":\"string\",\"maxLength\":63},\"event\":{\"type\":\"string\",\"maxLength\":24,"
    "\"description\":\"event only; emitted into the ring.\"},\"data\":{\"type\":\"string\",\"maxLength\":40,"
    "\"description\":\"event data.\"}}}}}}}}}}},"
    "{\"name\":\"screen_edit\",\"description\":\"Change the screen without re-sending it: "
    "{title?,theme?,clear?,set?:[row],delete?:[id]}. A set row inserts by id or replaces the row that "
    "already carries that id (keeping its position); delete removes the ids named; clear:true empties "
    "the rows. Rows use the screen_set row shape and limits (max 8, unique ids). Use this instead of "
    "screen_set for a small change: one row is far below the ~975-byte body at which some HTTP "
    "clients switch to Transfer-Encoding: chunked, which the device refuses with 501. Returns "
    "{rev,changed,rows}; a document that changes nothing does not bump rev.\","
    "\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{"
    "\"title\":{\"type\":\"string\",\"maxLength\":32},"
    "\"theme\":{\"type\":\"string\",\"enum\":[\"slate\",\"paper\",\"contrast\"]},"
    "\"clear\":{\"type\":\"boolean\",\"default\":false,\"description\":\"Empty the rows before set.\"},"
    "\"set\":{\"type\":\"array\",\"maxItems\":8,\"description\":\"Rows to insert or replace, by id.\","
    "\"items\":{\"type\":\"object\",\"required\":[\"type\"],\"description\":\"One row in the "
    "screen_set.rows shape (status, action, toggle, stepper, divider, climate, multi_status, "
    "scene_bar or message) with its own fields.\",\"properties\":{"
    "\"id\":{\"type\":\"string\",\"pattern\":\"^[a-z0-9][a-z0-9-]{0,31}$\"},"
    "\"type\":{\"type\":\"string\",\"enum\":[\"status\",\"action\",\"toggle\",\"stepper\",\"divider\","
    "\"climate\",\"multi_status\",\"scene_bar\",\"message\"]}}}},"
    "\"delete\":{\"type\":\"array\",\"maxItems\":8,\"description\":\"Row ids to remove; an unknown "
    "id is an error.\",\"items\":{\"type\":\"string\",\"pattern\":\"^[a-z0-9][a-z0-9-]{0,31}$\"}}}}},"
    "{\"name\":\"row_update\","
    "\"description\":\"Patch one existing row in place: no screen rebuild, no flicker. Only value, on,"
    " tone and label can change; type, entity,"
    " range and action changes need screen_set. id must match a row from screen_get. Returns {rev} (bumped only on "
    "a real change).\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"additionalProperties\":false,"
    "\"properties\":{\"id\":{\"type\":\"string\",\"description\":\"Row id from screen_get.\"},"
    "\"value\":{\"anyOf\":[{\"type\":\"string\",\"maxLength\":24},{\"type\":\"number\"}]},"
    "\"on\":{\"type\":\"boolean\"},\"tone\":{\"type\":\"string\",\"enum\":[\"ok\",\"warn\",\"err\",\"muted\"]},"
    "\"label\":{\"type\":\"string\",\"maxLength\":24}}}},{\"name\":\"alert\","
    "\"description\":\"Show a banner over the current screen to get the human's attention. tone ok|warn|err|muted ("
    "default warn). Non-sticky alerts auto-dismiss after timeoutMs (1000-60000,"
    " default 6000); sticky stays until dismiss. Returns {id} (integer); keep it to dismiss.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"title\"],\"additionalProperties\":false,"
    "\"properties\":{\"agent\":{\"type\":\"string\",\"maxLength\":24},\"title\":{\"type\":\"string\","
    "\"maxLength\":48},\"body\":{\"type\":\"string\",\"maxLength\":96},\"tone\":{\"type\":\"string\","
    "\"enum\":[\"ok\",\"warn\",\"err\",\"muted\"],\"default\":\"warn\"},\"sticky\":{\"type\":\"boolean\","
    "\"default\":false},\"timeoutMs\":{\"type\":\"integer\",\"minimum\":1000,\"maximum\":60000,\"default\":6000}}}},"
    "{\"name\":\"dismiss\","
    "\"description\":\"Dismiss an alert by the integer id returned from alert. Returns {ok}; {ok:false} for an unkn"
    "own id (not a tool error).\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],"
    "\"additionalProperties\":false,\"properties\":{\"id\":{\"type\":\"integer\"}}}},{\"name\":\"ask\","
    "\"description\":\"Ask the human a question and BLOCK until they tap an option or the per-call window expires ("
    "max 25000 ms, default 25000). 1-4 options, each {id,label,"
    "tone?}. The answer arrives in this same call: {promptId,option} | {promptId,timeout:true} | {promptId,"
    "replaced:true}. On timeout the prompt is held for a 10 s grace: continue with wait_for_answer"
    " within it, else it auto-dismisses (prompt_expired); do NOT re-issue ask (it replaces the prompt)."
    " urgent escalates the LED. Set the client HTTP timeout to >=30 s"
    ".\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"question\",\"options\"],"
    "\"additionalProperties\":false,\"properties\":{\"agent\":{\"type\":\"string\",\"maxLength\":24,"
    "\"description\":\"Shown as '<agent> asks:'.\"},\"question\":{\"type\":\"string\",\"maxLength\":128},"
    "\"options\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":4,\"items\":{\"type\":\"object\","
    "\"required\":[\"id\",\"label\"],\"additionalProperties\":false,\"properties\":{\"id\":{\"type\":\"string\","
    "\"maxLength\":16,\"description\":\"Returned verbatim as result.option.\"},\"label\":{\"type\":\"string\","
    "\"maxLength\":24},\"tone\":{\"type\":\"string\",\"enum\":[\"ok\",\"warn\",\"err\",\"muted\"]}}}},"
    "\"timeoutMs\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":25000,\"default\":25000},"
    "\"urgent\":{\"type\":\"boolean\",\"default\":false}}}},{\"name\":\"wait_for_answer\","
    "\"description\":\"Wait again on a pending prompt. Same result union as ask. A tool error means the prompt is n"
    "o longer pending (answered, cancelled or replaced); check events_get rather than retrying blindly.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"promptId\"],\"additionalProperties\":false,"
    "\"properties\":{\"promptId\":{\"type\":\"integer\"},\"timeoutMs\":{\"type\":\"integer\",\"minimum\":1,"
    "\"maximum\":25000,\"default\":25000}}}},{\"name\":\"cancel_prompt\","
    "\"description\":\"Cancel a pending ask prompt and remove its modal. Returns {ok:false} when it was not pending"
    ".\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"promptId\"],\"additionalProperties\":false,"
    "\"properties\":{\"promptId\":{\"type\":\"integer\"}}}},{\"name\":\"events_get\","
    "\"description\":\"Read the event ring after a cursor: taps, step/toggle changes, answers, cancellations,"
    " replacements and user_call. afterSeq is the last seq you saw (0 = oldest retained). Returns {events:[{seq,ts,"
    "row,kind,data}],nextSeq,"
    "dropped}. Ring capacity 16; overflow drops the oldest and increments dropped. ts is milliseconds since boot. P"
    "oll with nextSeq.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"afterSeq\"],"
    "\"additionalProperties\":false,\"properties\":{\"afterSeq\":{\"type\":\"integer\",\"minimum\":0,"
    "\"description\":\"Return events with seq > afterSeq.\"}}}},{\"name\":\"presence\","
    "\"description\":\"Show what you are doing in the device status strip. state thinking|idle|error; idle clears i"
    "t. Refresh at least every 60 s or it clears automatically. Returns {ok}.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"agent\",\"state\"],\"additionalProperties\":false,"
    "\"properties\":{\"agent\":{\"type\":\"string\",\"maxLength\":24},\"state\":{\"type\":\"string\","
    "\"enum\":[\"thinking\",\"idle\",\"error\"]},\"detail\":{\"type\":\"string\",\"maxLength\":40}}}},"
    "{\"name\":\"ha_states\","
    "\"description\":\"Read Home Assistant state. entity reads that entity directly (any entity); domain reads the "
    "screen's entity-bound rows in that domain; neither reads every bound entity. Returns [{entity,state,"
    "attrs}] where attrs is a fixed subset: friendly_name, unit_of_measurement, current_temperature, brightness,"
    " temperature. 503 when HA is not configured.\",\"inputSchema\":{\"type\":\"object\","
    "\"additionalProperties\":false,\"properties\":{\"entity\":{\"type\":\"string\",\"maxLength\":63,"
    "\"description\":\"e.g. sensor.living_temperature.\"},\"domain\":{\"type\":\"string\",\"maxLength\":23,"
    "\"description\":\"e.g. light.\"}}}},{\"name\":\"ha_call\",\"description\":\"Call a Home Assistant service,"
    " e.g. {domain:'light',service:'toggle',entity_id:'light.kitchen'} or {domain:'light',service:'turn_on',"
    "entity_id:'light.kitchen',data:{brightness:128}}. domain/service must match [a-z0-9_]+,"
    " entity_id [a-z0-9_.]+. Returns {ok}; 500 on transport failure, 503 when HA is unconfigured.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"domain\",\"service\"],\"additionalProperties\":false,"
    "\"properties\":{\"domain\":{\"type\":\"string\",\"maxLength\":23,\"pattern\":\"^[a-z0-9_]+$\"},"
    "\"service\":{\"type\":\"string\",\"maxLength\":32,\"pattern\":\"^[a-z0-9_]+$\"},"
    "\"entity_id\":{\"type\":\"string\",\"maxLength\":63,\"pattern\":\"^[a-z0-9_.]+$\"},"
    "\"data\":{\"type\":\"object\",\"description\":\"Service data merged into the request body.\"}}}},"
    "{\"name\":\"ha_scenes\","
    "\"description\":\"List all Home Assistant scenes the panel can offer, read on demand through one "
    "fixed server-side template (no caller input): [{entity,name}]. Returns 503 when HA is not "
    "configured or unreachable;\",\"inputSchema\":{\"type\":\"object\",\"properties\":{},"
    "\"additionalProperties\":false}},{\"name\":\"ha_config_get\","
    "\"description\":\"Read the Home Assistant endpoint configuration: {url,configured,"
    "hasToken}. The long-lived token is write-only and is never returned. Works (200) even when HA is unconfigured."
    "\",\"inputSchema\":{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}},"
    "{\"name\":\"ha_config_set\",\"description\":\"Configure the Home Assistant endpoint at runtime: {url?,"
    "token?}. url must be a plain http:// LAN URL (TLS is not supported on this MCU); token is an HA long-lived tok"
    "en stored in NVS and never returned or logged. Omitted values are unchanged, except a url change while a token is stored requires the token in the same call. Returns {url,configured,"
    "hasToken}; 400 with a reason on invalid input. This changes device configuration: only call it when the human "
    "asked.\",\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false,"
    "\"properties\":{\"url\":{\"type\":\"string\",\"maxLength\":96,\"description\":\"Plain http:// base URL,"
    " e.g. http://homeassistant.local:8123.\"},\"token\":{\"type\":\"string\",\"maxLength\":256,"
    "\"description\":\"HA long-lived access token (write-only).\"}}}},{\"name\":\"device_status\","
    "\"description\":\"Firmware, IP, WiFi SSID, uptimeSec, free heap, WiFi and HA health, haUrl (never the token),"
    " screen rev and pendingPrompt. Use before a large screen or to see whether a prompt is pending.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}},"
    "{\"name\":\"set_brightness\","
    "\"description\":\"Set the panel backlight 0-100 percent. Persisted in NVS across reboot. Returns {ok}.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"percent\"],\"additionalProperties\":false,"
    "\"properties\":{\"percent\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100}}}},{\"name\":\"help\","
    "\"description\":\"Return the on-device usage guide, so you can drive the device without leaving it."
    " section=all (default) covers the screen JSON shape, theme presets, row types, action kinds, limits, the tool"
    " list, client connection recipes and auth. section=rows returns the full 9-row-type reference - status,"
    " action, toggle, stepper, divider, climate, multi_status, scene_bar, message - with each type's fields,"
    " limits and what a tap does. Other sections: screen, actions, tools, client, auth. Use it when unsure how to"
    " call another tool or what to draw.\",\"inputSchema\":{\"type\":\"object\","
    "\"additionalProperties\":false,\"properties\":{\"section\":{\"type\":\"string\",\"enum\":[\"screen\",\"rows\","
    "\"actions\",\"tools\",\"client\",\"auth\",\"all\"],\"default\":\"all\","
    "\"description\":\"rows = the 9 row types with fields, limits and tap behaviour; all = the whole guide;"
    " screen = screen JSON and theme; actions = action kinds; tools = the tool list; client = connection"
    " recipes; auth = bearer rules.\"}}}}]}";

static void append_escaped(char *out, size_t cap, size_t *used, const char *text) {
    for (const char *p = text; *p != '\0' && *used + 2 < cap; p++) {
        const unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            out[(*used)++] = '\\';
            out[(*used)++] = (char)c;
        } else if (c == '\n') {
            out[(*used)++] = '\\';
            out[(*used)++] = 'n';
        } else if (c < 0x20) {
            // Control characters do not appear in tool output; replace rather than emit invalid JSON.
            out[(*used)++] = ' ';
        } else {
            out[(*used)++] = (char)c;
        }
    }
    out[*used] = '\0';
}

static int error_response(const char *id, int code, const char *message, char *out, size_t cap) {
    snprintf(out, cap, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":\"%s\"}}",
             id, code, message);
    return 200;
}

// The two tools that park on the prompt semaphore for up to 25 s. Kept in one place so the transport
// classifier and the dispatcher cannot disagree about which calls need their own task (F16).
bool cyd_mcp_tool_defers(const char *name) {
    return name != NULL && (strcmp(name, "ask") == 0 || strcmp(name, "wait_for_answer") == 0);
}

bool cyd_mcp_deferred_call(const char *body, size_t len, cyd_mcp_call_t *call) {
    if (body == NULL || call == NULL) return false;
    call->id[0] = '\0';
    call->name[0] = '\0';
    call->arguments = NULL;
    call->arguments_len = 0;

    cyd_json_t cursor;
    cyd_json_init(&cursor, body, len);
    if (!cyd_json_eat(&cursor, '{')) return false;

    char id[64] = "null";
    bool have_id = false;
    char method[40] = "";
    const char *params = NULL;
    size_t params_len = 0;
    bool have_params = false;

    if (!cyd_json_eat(&cursor, '}')) {
        do {
            char member[24];
            if (!cyd_json_member(&cursor, member, sizeof(member))) return false;
            if (strcmp(member, "id") == 0) {
                const char *raw = NULL;
                size_t span = 0;
                if (!cyd_json_raw(&cursor, &raw, &span) || span >= sizeof(id)) return false;
                memcpy(id, raw, span);
                id[span] = '\0';
                have_id = true;
            } else if (strcmp(member, "method") == 0) {
                if (!cyd_json_string(&cursor, method, sizeof(method))) return false;
            } else if (strcmp(member, "params") == 0) {
                if (!cyd_json_raw(&cursor, &params, &params_len)) return false;
                have_params = true;
            } else if (!cyd_json_skip(&cursor)) {
                return false;
            }
        } while (cyd_json_eat(&cursor, ','));
        if (!cyd_json_eat(&cursor, '}')) return false;
    }

    // A notification has no id and is never executed (cyd_mcp_handle answers 202). A malformed or
    // non-tools/call request falls through to the synchronous dispatcher, which owns its errors.
    if (!have_id || strcmp(id, "null") == 0) return false;
    if (strcmp(method, "tools/call") != 0 || !have_params) return false;

    char name[40];
    if (!args_string(params, params_len, "name", name, sizeof(name))) return false;
    if (!cyd_mcp_tool_defers(name)) return false;

    const char *arguments = "{}";
    size_t arguments_len = 2;
    const char *raw = NULL;
    size_t raw_len = 0;
    if (args_find(params, params_len, "arguments", &raw, &raw_len)) {
        arguments = raw;
        arguments_len = raw_len;
    }

    memcpy(call->id, id, strlen(id) + 1);
    memcpy(call->name, name, strlen(name) + 1);
    call->arguments = arguments;
    call->arguments_len = arguments_len;
    return true;
}

// One response shape for the synchronous dispatcher and the deferred task: the same result envelope,
// the same escaping and the same error message fallback. `id` is already validated JSON (a raw span).
int cyd_mcp_tool_response(const char *id, const char *name, const char *arguments,
                          size_t arguments_len, char *out, size_t cap) {
    char *result = malloc(4096);
    if (result == NULL) {
        return error_response(id, -32603, "out of memory", out, cap);
    }
    char err[128] = "";
    const cyd_api_result_t code =
        cyd_api_call(name, arguments, arguments_len, result, 4096, err, sizeof(err));
    const int head = snprintf(out, cap,
                              "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"content\":[{\"type\":"
                              "\"text\",\"text\":\"",
                              id);
    if (head <= 0 || (size_t)head >= cap) {
        free(result);
        return error_response(id, -32603, "response buffer too small", out, cap);
    }
    size_t used = (size_t)head;
    if (code == CYD_API_OK) {
        append_escaped(out, cap, &used, result);
    } else {
        append_escaped(out, cap, &used, err[0] != '\0' ? err : "tool failed");
    }
    snprintf(out + used, cap - used, "\"}],\"isError\":%s}}", code == CYD_API_OK ? "false" : "true");
    free(result);
    return 200;
}

int cyd_mcp_handle(const char *body, size_t len, char *out, size_t cap) {
    if (cap > 0) out[0] = '\0';

    cyd_json_t cursor;
    cyd_json_init(&cursor, body, len);
    if (!cyd_json_eat(&cursor, '{')) {
        return error_response("null", -32700, "parse error", out, cap);
    }

    char id[64] = "null";
    char method[40] = "";
    const char *params = NULL;
    size_t params_len = 0;
    bool have_params = false;

    if (!cyd_json_eat(&cursor, '}')) {
        do {
            char name[24];
            if (!cyd_json_member(&cursor, name, sizeof(name))) {
                return error_response(id, -32700, "parse error", out, cap);
            }
            if (strcmp(name, "id") == 0) {
                const char *raw = NULL;
                size_t span = 0;
                if (!cyd_json_raw(&cursor, &raw, &span) || span >= sizeof(id)) {
                    return error_response("null", -32700, "invalid id", out, cap);
                }
                memcpy(id, raw, span);
                id[span] = '\0';
            } else if (strcmp(name, "method") == 0) {
                if (!cyd_json_string(&cursor, method, sizeof(method))) {
                    return error_response(id, -32700, "method must be a string", out, cap);
                }
            } else if (strcmp(name, "params") == 0) {
                have_params = cyd_json_raw(&cursor, &params, &params_len);
                if (!have_params) {
                    return error_response(id, -32700, "invalid params", out, cap);
                }
            } else if (!cyd_json_skip(&cursor)) {
                return error_response(id, -32700, "parse error", out, cap);
            }
        } while (cyd_json_eat(&cursor, ','));
        if (!cyd_json_eat(&cursor, '}')) {
            return error_response(id, -32700, "unterminated request", out, cap);
        }
    }

    if (method[0] == '\0') {
        return error_response(id, -32600, "invalid request: method is required", out, cap);
    }
    const bool notification = strcmp(id, "null") == 0;

    if (strcmp(method, "initialize") == 0) {
        if (notification) return 202;
        snprintf(out, cap,
                 "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"protocolVersion\":\"%s\","
                 "\"capabilities\":{\"tools\":{}},\"serverInfo\":{\"name\":\"cyd4agents\","
                 "\"version\":\"%s\"}}}",
                 id, MCP_PROTOCOL, CYD_FW_VERSION);
        return 200;
    }
    if (strcmp(method, "notifications/initialized") == 0 || strcmp(method, "notifications/cancelled") == 0) {
        return 202;
    }
    if (strcmp(method, "ping") == 0) {
        if (notification) return 202;
        snprintf(out, cap, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{}}", id);
        return 200;
    }
    if (strcmp(method, "tools/list") == 0) {
        if (notification) return 202;
        const int head = snprintf(out, cap, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":", id);
        if (head <= 0 || (size_t)head + strlen(TOOLS_JSON) + 2 > cap) {
            return error_response(id, -32603, "response buffer too small", out, cap);
        }
        memcpy(out + head, TOOLS_JSON, strlen(TOOLS_JSON));
        out[head + strlen(TOOLS_JSON)] = '}';
        out[head + strlen(TOOLS_JSON) + 1] = '\0';
        return 200;
    }
    if (strcmp(method, "tools/call") == 0) {
        if (notification) return 202;
        // An authenticated MCP tools/call is the visible sign of an agent driving the device: flash
        // the blue LED for a moment (status.h). This is a hook, not a polling thread.
        cyd_status_note_agent_call();
        if (!have_params) {
            return error_response(id, -32602, "params are required", out, cap);
        }
        char name[40];
        if (!args_string(params, params_len, "name", name, sizeof(name))) {
            return error_response(id, -32602, "params.name is required", out, cap);
        }
        const char *arguments = "{}";
        size_t arguments_len = 2;
        const char *raw = NULL;
        size_t raw_len = 0;
        if (args_find(params, params_len, "arguments", &raw, &raw_len)) {
            arguments = raw;
            arguments_len = raw_len;
        }
        return cyd_mcp_tool_response(id, name, arguments, arguments_len, out, cap);
    }

    ESP_LOGW(TAG, "unknown method %s", method);
    return error_response(id, -32601, "method not found", out, cap);
}
