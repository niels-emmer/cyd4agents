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
    "of {label<=10,entity=scene.*}) and message (sender<=16,text<=120; value is a text alias; a tap "
    "opens a detail sheet with the full text, sender and device-set ts). "
    "entity (label,entity; optional domain/options/min/max/step) is a generic HA control: the poller "
    "keeps its live state, and a tap opens a domain sheet (light/switch/fan, cover, lock, "
    "media_player, vacuum, scene, select/input_select, number/input_number; climate has its own "
    "row), and timer (label,seconds 1-86400; a countdown whose tap opens a Start/Pause/Reset sheet "
    "and whose completion raises an alert and a timer_done event), and clock (optional label, showDate "
    "default true; local HH:MM from SNTP + tzOffsetMin with a date line). An action kind ha_event fires a "
    "Home Assistant event (POST /api/events/<event>; event [a-z0-9_]+, data<=40 as its string "
    "payload) so an HA automation can react or wake an agent when a human taps the button. theme is "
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
    "\"multi_status\",\"scene_bar\",\"message\",\"entity\",\"timer\",\"clock\"]},"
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
    "\"text\":{\"type\":\"string\",\"maxLength\":120,\"description\":\"Message body (2-line preview; "
    "tap opens the full text).\"},"
    "\"ts\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"Message only, device-owned Unix epoch "
    "seconds stamped when the text was set (UTC); screen_get fills it and unchanged content keeps it.\"},"
    "\"seconds\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":86400,\"description\":\"timer row "
    "duration in seconds (1-86400). Runtime state is RAM-only: a reboot returns the timer to idle.\"},"
    "\"showDate\":{\"type\":\"boolean\",\"description\":\"clock row only: show the short date line "
    "(default true); the time is local HH:MM from SNTP plus the display policy tzOffsetMin, or --:-- "
    "while the clock is unsynced.\"},"

    "\"items\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":4,\"description\":\"multi_status (max 3) or "
    "scene_bar (max 4) cells.\",\"items\":{\"type\":\"object\",\"required\":[\"label\"],"
    "\"additionalProperties\":false,\"properties\":{\"label\":{\"type\":\"string\",\"maxLength\":16},"
    "\"value\":{\"anyOf\":[{\"type\":\"string\",\"maxLength\":24},{\"type\":\"number\"}]},"
    "\"unit\":{\"type\":\"string\",\"maxLength\":9},\"entity\":{\"type\":\"string\",\"maxLength\":63},"
    "\"attr\":{\"type\":\"string\",\"maxLength\":24},\"tone\":{\"type\":\"string\","
    "\"enum\":[\"ok\",\"warn\",\"err\",\"muted\"]}}}},"
    "\"options\":{\"type\":\"array\",\"minItems\":1,\"maxItems\":4,\"description\":\"select/input_select "
    "only: 1-4 choice labels for the entity sheet; each <=24 chars, no quotes or backslashes.\","
    "\"items\":{\"type\":\"string\",\"maxLength\":24}},"
    "\"domain\":{\"type\":\"string\",\"description\":\"entity rows only: optional domain that must "
    "equal the entity prefix (inferred otherwise).\"},"
    "\"action\":{\"type\":\"object\",\"required\":[\"kind\"],\"additionalProperties\":false,"
    "\"properties\":{\"kind\":{\"type\":\"string\",\"enum\":[\"ha\",\"ha_scene\",\"ha_event\",\"event\",\"none\"]},"
    "\"domain\":{\"type\":\"string\",\"maxLength\":19,\"description\":\"ha only, e.g. light.\"},"
    "\"service\":{\"type\":\"string\",\"maxLength\":32,\"description\":\"ha only, e.g. toggle.\"},"
    "\"entity\":{\"type\":\"string\",\"maxLength\":63},\"event\":{\"type\":\"string\",\"maxLength\":24,"
    "\"description\":\"event kind: the ring event name; ha_event: the HA event name ([a-z0-9_]+, becomes the URL path).\"},"
    "\"data\":{\"type\":\"string\",\"maxLength\":40,"
    "\"description\":\"event data (for ha_event: the string payload sent with the HA event).\"}}}}}}}}}}},"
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
    "scene_bar, message, entity, timer or clock) with its own fields.\",\"properties\":{"
    "\"id\":{\"type\":\"string\",\"pattern\":\"^[a-z0-9][a-z0-9-]{0,31}$\"},"
    "\"type\":{\"type\":\"string\",\"enum\":[\"status\",\"action\",\"toggle\",\"stepper\",\"divider\","
    "\"climate\",\"multi_status\",\"scene_bar\",\"message\",\"entity\",\"timer\",\"clock\"]}}}},"
    "\"delete\":{\"type\":\"array\",\"maxItems\":8,\"description\":\"Row ids to remove; an unknown "
    "id is an error.\",\"items\":{\"type\":\"string\",\"pattern\":\"^[a-z0-9][a-z0-9-]{0,31}$\"}}}}},"
    "{\"name\":\"row_update\","
    "\"description\":\"Patch one existing row in place: no screen rebuild, no flicker. Only value, on,"
    " tone and label can change; type, entity,"
    " range and action changes need screen_set. value is capped at 24 chars (on a message row that "
    "replaces the text and re-stamps it; use screen_edit set for a longer note). id must match a row "
    "from screen_get. Returns {rev} (bumped only on a real change).\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"id\"],\"additionalProperties\":false,"
    "\"properties\":{\"id\":{\"type\":\"string\",\"description\":\"Row id from screen_get.\"},"
    "\"value\":{\"anyOf\":[{\"type\":\"string\",\"maxLength\":24},{\"type\":\"number\"}]},"
    "\"on\":{\"type\":\"boolean\"},\"tone\":{\"type\":\"string\",\"enum\":[\"ok\",\"warn\",\"err\",\"muted\"]},"
    "\"label\":{\"type\":\"string\",\"maxLength\":24}}}},{\"name\":\"alert\","
    "\"description\":\"Show a banner over the current screen to get the human's attention. tone ok|warn|err|muted ("
    "default warn). Non-sticky alerts auto-dismiss after timeoutMs (1000-60000,"
    " default 6000); sticky stays until dismiss. Optional at (UTC epoch seconds, at most 24 h ahead, "
    "requires a synced clock) schedules the banner: it appears when the device clock reaches at and "
    "lives timeoutMs from there; a time already due shows now. Returns {id} (integer); keep it to "
    "dismiss (dismiss also cancels a scheduled alert).\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"title\"],\"additionalProperties\":false,"
    "\"properties\":{\"agent\":{\"type\":\"string\",\"maxLength\":24},\"title\":{\"type\":\"string\","
    "\"maxLength\":48},\"body\":{\"type\":\"string\",\"maxLength\":96},\"tone\":{\"type\":\"string\","
    "\"enum\":[\"ok\",\"warn\",\"err\",\"muted\"],\"default\":\"warn\"},\"sticky\":{\"type\":\"boolean\","
    "\"default\":false},\"timeoutMs\":{\"type\":\"integer\",\"minimum\":1000,\"maximum\":60000,\"default\":6000},"
    "\"at\":{\"type\":\"integer\",\"minimum\":0,\"description\":\"UTC epoch seconds to show a scheduled "
    "alert (at most 24 h ahead; needs a synced clock).\"}}}},"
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
    "\"description\":\"Read the event history after a cursor: taps, step/toggle changes, timer controls (kind"
    " timer, data start|pause|reset), timer_done, answers, cancellations,"
    " replacements and user_call. History is durable: the newest 64 events persist across reboots and seq contin"
    "ues after the last stored event. afterSeq is the last seq you saw (0 = oldest retained). Optional since (Uni"
    "x epoch seconds) returns only events at or after that wall-clock time (events without at while the clock is"
    " unsynced are skipped). Returns {events:[{seq,ts,at?,row,kind,data}],nextSeq,dropped,more?}: ts is millisec"
    "onds since boot, at is UTC epoch seconds when the clock is synced (omitted otherwise). If more is true the "
    "reply was truncated to fit: call again with afterSeq=nextSeq. dropped counts events evicted after the histo"
    "ry filled.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"afterSeq\"],"
    "\"additionalProperties\":false,\"properties\":{\"afterSeq\":{\"type\":\"integer\",\"minimum\":0,"
    "\"description\":\"Return events with seq > afterSeq.\"},\"since\":{\"type\":\"integer\",\"minimum\":0,"
    "\"description\":\"Only events with at >= since (UTC epoch seconds).\"}}}},{\"name\":\"presence\","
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
    "\"additionalProperties\":false}},{\"name\":\"ha_entities\","
    "\"description\":\"List every Home Assistant entity in one domain, read on demand through one "
    "fixed server-side template (no caller input): [{entity,name,state}]. Domains: light, switch, "
    "fan, cover, lock, media_player, vacuum, scene, select, input_select, number, input_number. "
    "limit is 1-48 (default 48). Use it to discover entity ids for entity rows. Returns 503 when HA "
    "is not configured or unreachable.\",\"inputSchema\":{\"type\":\"object\",\"required\":[\"domain\"],"
    "\"additionalProperties\":false,\"properties\":{\"domain\":{\"type\":\"string\",\"maxLength\":23,"
    "\"description\":\"light, switch, fan, cover, lock, media_player, vacuum, scene, select, "
    "input_select, number or input_number.\"},\"limit\":{\"type\":\"integer\",\"minimum\":1,"
    "\"maximum\":48,\"default\":48,\"description\":\"At most this many entries.\"}}}},"
    "{\"name\":\"ha_config_get\","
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
    "\"description\":\"Firmware, IP, DHCP hostname, WiFi SSID, uptimeSec, free heap, WiFi and HA health, haUrl (never the token),"
    " screen rev, pendingPrompt, and the wall clock: time (UTC epoch seconds, 0 while unsynced), synced (bool) and "
    "tzOffsetMin (the display policy UTC offset). Use before a large screen or to see whether a prompt is pending.\","
    "\"inputSchema\":{\"type\":\"object\",\"properties\":{},\"additionalProperties\":false}},"
    "{\"name\":\"set_brightness\","
    "\"description\":\"Set the panel backlight 0-100 percent. Persisted in NVS across reboot. Returns {ok}.\","
    "\"inputSchema\":{\"type\":\"object\",\"required\":[\"percent\"],\"additionalProperties\":false,"
    "\"properties\":{\"percent\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100}}}},"
    "{\"name\":\"display_config\","
    "\"description\":\"Get or set the persisted display policy. Empty arguments read it; any field sets it and "
    "the resulting policy is returned. quietFrom/quietTo are local HH:MM (given together) and enable a quiet window "
    "that dims the panel to quietBrightness (0-100); with themeSchedule the renderer uses nightTheme during that "
    "window and dayTheme otherwise (a pending prompt always shows at the user brightness). dayTheme/nightTheme are "
    "slate, paper or contrast; tzOffsetMin (-720..840) is a fixed UTC offset (no DST rules). Changes persist in "
    "NVS. This is device configuration: only change it when the human asked.\","
    "\"inputSchema\":{\"type\":\"object\",\"additionalProperties\":false,\"properties\":{"
    "\"tzOffsetMin\":{\"type\":\"integer\",\"minimum\":-720,\"maximum\":840,\"description\":\"Local UTC "
    "offset in minutes.\"},\"quiet\":{\"type\":\"boolean\",\"description\":\"Enable or disable quiet "
    "hours.\"},\"quietFrom\":{\"type\":\"string\",\"pattern\":\"^([01][0-9]|2[0-3]):[0-5][0-9]$\","
    "\"description\":\"Quiet window start (local HH:MM); send with quietTo.\"},"
    "\"quietTo\":{\"type\":\"string\",\"pattern\":\"^([01][0-9]|2[0-3]):[0-5][0-9]$\","
    "\"description\":\"Quiet window end (local HH:MM); may wrap past midnight.\"},"
    "\"quietBrightness\":{\"type\":\"integer\",\"minimum\":0,\"maximum\":100},"
    "\"themeSchedule\":{\"type\":\"boolean\",\"description\":\"Use dayTheme/nightTheme by time.\"},"
    "\"dayTheme\":{\"type\":\"string\",\"enum\":[\"slate\",\"paper\",\"contrast\"]},"
    "\"nightTheme\":{\"type\":\"string\",\"enum\":[\"slate\",\"paper\",\"contrast\"]}}}},{\"name\":\"help\","
    "\"description\":\"Return the on-device usage guide, so you can drive the device without leaving it."
    " section=all (default) covers the screen JSON shape, theme presets, row types, action kinds, limits, the tool"
    " list, client connection recipes and auth. section=rows returns the full 12-row-type reference - status,"
    " action, toggle, stepper, divider, climate, multi_status, scene_bar, message, entity, timer, clock - with each type's fields,"
    " limits and what a tap does. Other sections: screen, actions, tools, client, auth. Use it when unsure how to"
    " call another tool or what to draw.\",\"inputSchema\":{\"type\":\"object\","
    "\"additionalProperties\":false,\"properties\":{\"section\":{\"type\":\"string\",\"enum\":[\"screen\",\"rows\","
    "\"actions\",\"tools\",\"client\",\"auth\",\"all\"],\"default\":\"all\","
    "\"description\":\"rows = the 12 row types with fields, limits and tap behaviour; all = the whole guide;"
    " screen = screen JSON and theme; actions = action kinds; tools = the tool list; client = connection"
    " recipes; auth = bearer rules.\"}}}}]}";

// The response builders below can either fill a caller buffer (tests, small replies) or stream
// through an emit callback (cyd_mcp_emit_fn, mcp.h). The transport streams so a tools/call never
// needs a buffer large enough for the whole reply: at a fragmented ~7 KB largest block a 16 KB
// transient could not be allocated.
static int error_response(const char *id, int code, const char *message, char *out, size_t cap) {
    snprintf(out, cap, "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":%d,\"message\":\"%s\"}}",
             id, code, message);
    return 200;
}

// Escapes a tool result as a JSON string body, emitting it in small pieces. Quotes and backslashes
// are doubled, a newline becomes \n and a control byte becomes a space, exactly as the previous
// one-buffer escaper did; chunks concatenate, so a multi-byte UTF-8 sequence may span two of them.
static void emit_escaped(cyd_mcp_emit_fn emit, void *ctx, const char *text) {
    char buf[192];
    size_t used = 0;
    for (const char *p = text; *p != '\0'; p++) {
        if (used + 2 > sizeof(buf)) {
            emit(ctx, buf, used);
            used = 0;
        }
        const unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            buf[used++] = '\\';
            buf[used++] = (char)c;
        } else if (c == '\n') {
            buf[used++] = '\\';
            buf[used++] = 'n';
        } else if (c < 0x20) {
            buf[used++] = ' ';
        } else {
            buf[used++] = (char)c;
        }
    }
    if (used > 0) emit(ctx, buf, used);
}

// The tools/list body is static and ~14.8 KB; it is streamed straight from flash/rodata so listing
// the tools allocates nothing on the heap.
const char *cyd_mcp_tools_json(size_t *len) {
    if (len != NULL) *len = sizeof(TOOLS_JSON) - 1;
    return TOOLS_JSON;
}

// The two tools that park on the prompt semaphore for up to 25 s. Kept in one place so the transport
// classifier and the dispatcher cannot disagree about which calls need their own task (F16).
bool cyd_mcp_tool_defers(const char *name) {
    return name != NULL && (strcmp(name, "ask") == 0 || strcmp(name, "wait_for_answer") == 0);
}

// Parses the outer JSON-RPC envelope once. Returns false for anything cyd_mcp_handle must own: a
// malformed body, or a notification (no id) which is never executed.
typedef struct {
    char id[64];
    char method[40];
    const char *params;
    size_t params_len;
    bool have_params;
} mcp_envelope_t;

static bool parse_envelope(const char *body, size_t len, mcp_envelope_t *env) {
    if (body == NULL || env == NULL) return false;
    bool have_id = false;
    env->method[0] = '\0';
    env->params = NULL;
    env->params_len = 0;
    env->have_params = false;

    cyd_json_t cursor;
    cyd_json_init(&cursor, body, len);
    if (!cyd_json_eat(&cursor, '{')) return false;

    if (!cyd_json_eat(&cursor, '}')) {
        do {
            char member[24];
            if (!cyd_json_member(&cursor, member, sizeof(member))) return false;
            if (strcmp(member, "id") == 0) {
                const char *raw = NULL;
                size_t span = 0;
                if (!cyd_json_raw(&cursor, &raw, &span) || span >= sizeof(env->id)) return false;
                memcpy(env->id, raw, span);
                env->id[span] = '\0';
                have_id = true;
            } else if (strcmp(member, "method") == 0) {
                if (!cyd_json_string(&cursor, env->method, sizeof(env->method))) return false;
            } else if (strcmp(member, "params") == 0) {
                if (!cyd_json_raw(&cursor, &env->params, &env->params_len)) return false;
                env->have_params = true;
            } else if (!cyd_json_skip(&cursor)) {
                return false;
            }
        } while (cyd_json_eat(&cursor, ','));
        if (!cyd_json_eat(&cursor, '}')) return false;
    }
    if (!have_id || strcmp(env->id, "null") == 0) return false;
    return true;
}

bool cyd_mcp_tool_call(const char *body, size_t len, cyd_mcp_call_t *call) {
    if (call == NULL) return false;
    call->id[0] = '\0';
    call->name[0] = '\0';
    call->arguments = NULL;
    call->arguments_len = 0;

    mcp_envelope_t env;
    if (!parse_envelope(body, len, &env)) return false;
    if (strcmp(env.method, "tools/call") != 0 || !env.have_params) return false;
    if (!args_string(env.params, env.params_len, "name", call->name, sizeof(call->name))) {
        return false;
    }
    const char *arguments = "{}";
    size_t arguments_len = 2;
    const char *raw = NULL;
    size_t raw_len = 0;
    if (args_find(env.params, env.params_len, "arguments", &raw, &raw_len)) {
        arguments = raw;
        arguments_len = raw_len;
    }
    memcpy(call->id, env.id, strlen(env.id) + 1);
    call->arguments = arguments;
    call->arguments_len = arguments_len;
    return true;
}

// True for a well-formed, non-notification tools/list request; writes its id into `id`.
bool cyd_mcp_is_tools_list(const char *body, size_t len, char *id, size_t id_cap) {
    mcp_envelope_t env;
    if (id == NULL || id_cap == 0 || !parse_envelope(body, len, &env)) return false;
    if (strcmp(env.method, "tools/list") != 0) return false;
    const size_t n = strlen(env.id);
    if (n + 1 > id_cap) return false;
    memcpy(id, env.id, n + 1);
    return true;
}

bool cyd_mcp_deferred_call(const char *body, size_t len, cyd_mcp_call_t *call) {
    return cyd_mcp_tool_call(body, len, call) && cyd_mcp_tool_defers(call->name);
}

// One response shape for the buffer and streaming paths: the same result envelope, the same escaping
// and the same error message fallback. `id` is already validated JSON (a raw span).
static int tool_response_emit(const char *id, const char *name, const char *arguments,
                              size_t arguments_len, cyd_mcp_emit_fn emit, void *ctx, bool *ok) {
    // F-1: the transport's earlier scan looks for a literal quoted tool name in the body, which a
    // JSON escape evades (`screen\u005fset` decodes to `screen_set`). Re-check the heap guard on the
    // *decoded* name here, the one chokepoint both the buffer and streaming paths share, so the
    // guard is symmetric with the REST mirror. A refusal is the same structured guard message as
    // the HTTP 503, carried as a tool error in the JSON-RPC result.
    if (cyd_tool_is_heavy(name) && !cyd_heap_guard_admit(name)) {
        char head[160];
        const int head_len = snprintf(head, sizeof(head),
                                      "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"content\":[{\"type\":"
                                      "\"text\",\"text\":\"",
                                      id);
        if (head_len > 0 && (size_t)head_len < sizeof(head)) emit(ctx, head, (size_t)head_len);
        emit_escaped(emit, ctx, cyd_heap_guard_error());
        static const char tail[] = "\"}],\"isError\":true}}";
        emit(ctx, tail, sizeof(tail) - 1);
        if (ok != NULL) *ok = false;
        return 200;
    }
    char *result = malloc(4096);
    if (result == NULL) {
        char reply[128];
        const int n = snprintf(reply, sizeof(reply),
                               "{\"jsonrpc\":\"2.0\",\"id\":%s,\"error\":{\"code\":-32603,"
                               "\"message\":\"out of memory\"}}",
                               id);
        if (n > 0 && (size_t)n < sizeof(reply)) emit(ctx, reply, (size_t)n);
        if (ok != NULL) *ok = false;
        return 200;
    }
    char err[128] = "";
    const cyd_api_result_t code =
        cyd_api_call(name, arguments, arguments_len, result, 4096, err, sizeof(err));
    if (ok != NULL) *ok = code == CYD_API_OK;

    char head[160];
    const int head_len = snprintf(head, sizeof(head),
                                  "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":{\"content\":[{\"type\":"
                                  "\"text\",\"text\":\"",
                                  id);
    if (head_len > 0 && (size_t)head_len < sizeof(head)) emit(ctx, head, (size_t)head_len);
    emit_escaped(emit, ctx, code == CYD_API_OK ? result : (err[0] != '\0' ? err : "tool failed"));
    char tail[40];
    const int tail_len =
        snprintf(tail, sizeof(tail), "\"}],\"isError\":%s}}", code == CYD_API_OK ? "false" : "true");
    if (tail_len > 0 && (size_t)tail_len < sizeof(tail)) emit(ctx, tail, (size_t)tail_len);
    free(result);
    return 200;
}

// Collects emitted pieces into a caller buffer (tests and any small reply). Truncation is bounded by
// the buffer, never by an allocation, and the result stays NUL-terminated.
typedef struct {
    char *out;
    size_t cap;
    size_t used;
} mcp_buf_sink_t;

static void buf_emit(void *ctx, const char *data, size_t len) {
    mcp_buf_sink_t *sink = (mcp_buf_sink_t *)ctx;
    if (sink->cap == 0 || sink->used + 1 >= sink->cap) return;
    size_t room = sink->cap - 1 - sink->used;
    if (len > room) len = room;
    memcpy(sink->out + sink->used, data, len);
    sink->used += len;
    sink->out[sink->used] = '\0';
}

int cyd_mcp_tool_response(const char *id, const char *name, const char *arguments,
                          size_t arguments_len, char *out, size_t cap) {
    mcp_buf_sink_t sink = {out, cap, 0};
    if (cap > 0) out[0] = '\0';
    return tool_response_emit(id, name, arguments, arguments_len, buf_emit, &sink, NULL);
}

// Streams one tools/call result. The only heap allocation is the 4 KB tool-result buffer; the
// envelope and the escaped body are sent in small pieces. `ok` reports the tool's success so the
// transport can keep mirroring set_brightness into NVS.
int cyd_mcp_tool_stream(const cyd_mcp_call_t *call, cyd_mcp_emit_fn emit, void *ctx, bool *ok) {
    if (call == NULL || emit == NULL) return 200;
    return tool_response_emit(call->id, call->name, call->arguments, call->arguments_len, emit, ctx,
                              ok);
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
