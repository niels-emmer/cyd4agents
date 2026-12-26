// Device-facing api.c tools through cyd_api_call(): device_status (/api/device) — the WiFi SSID,
// uptimeSec and HA URL are added and the HA token is never present; and help — every section fits the
// 4096-byte buffer mcp.c allocates for one MCP tool result.
#include <stdint.h>
#include <string.h>

#include "api.h"
#include "board.h"  // CYD_FW_VERSION, so a version bump does not break this test
#include "display_policy_logic.h"
#include "events.h"
#include "ha.h"
#include "model.h"
#include "test.h"

extern void stub_reset_clock(void);
extern void stub_advance_us(int64_t delta_us);

// --- stubs for the pieces device_status does not exercise ---------------------------------------
void cyd_app_mark_agent_screen(void) {}
void cyd_display_backlight(uint8_t percent) { (void)percent; }
void cyd_status_note_agent_call(void) {}
void cyd_status_note_error(void) {}
void cyd_status_clear_error(void) {}
// The two-slot store is not mounted on the host: record what persist_screen() would have written.
static bool g_store_ready;
static int g_store_saves;
static char g_store_doc[4096];
bool cyd_screen_store_ready(void) { return g_store_ready; }
esp_err_t cyd_screen_store_save(const char *json, size_t len) {
    g_store_saves++;
    snprintf(g_store_doc, sizeof(g_store_doc), "%s", json != NULL ? json : "");
    return len > 0 ? ESP_OK : ESP_FAIL;
}
uint32_t cyd_alerts_add(const char *agent, const char *title, const char *body, cyd_tone_t tone,
                        bool sticky, uint32_t timeout_ms) {
    (void)agent;
    (void)title;
    (void)body;
    (void)tone;
    (void)sticky;
    (void)timeout_ms;
    return 1;
}
uint32_t cyd_alerts_add_at(const char *agent, const char *title, const char *body, cyd_tone_t tone,
                           bool sticky, uint32_t timeout_ms, uint32_t at_epoch) {
    (void)agent;
    (void)title;
    (void)body;
    (void)tone;
    (void)sticky;
    (void)timeout_ms;
    (void)at_epoch;
    return 1;
}
static cyd_display_policy_t g_policy;
static bool g_policy_set;
cyd_display_policy_t cyd_display_policy_get(void) {
    if (!g_policy_set) {
        g_policy = cyd_policy_default();
        g_policy_set = true;
    }
    return g_policy;
}
bool cyd_display_policy_set(const cyd_display_policy_t *policy, char *err, size_t err_cap) {
    if (policy == NULL) return false;
    g_policy = *policy;
    g_policy_set = true;
    (void)err;
    (void)err_cap;
    return true;
}
void cyd_display_policy_note_brightness(uint8_t percent) { (void)percent; }
bool cyd_alerts_dismiss(uint32_t id, bool from_lvgl) {
    (void)id;
    (void)from_lvgl;
    return true;
}
bool cyd_prompt_ask(const char *agent, const char *question, const cyd_prompt_option_t *options,
                    int option_count, bool urgent, cyd_prompt_t *created, char *err, size_t err_cap) {
    (void)agent;
    (void)question;
    (void)options;
    (void)option_count;
    (void)urgent;
    (void)created;
    (void)err;
    (void)err_cap;
    return false;
}
bool cyd_prompt_wait(uint32_t prompt_id, uint32_t timeout_ms, char *option, size_t option_cap,
                     bool *timed_out, bool *replaced, bool *cancelled) {
    (void)prompt_id;
    (void)timeout_ms;
    (void)option;
    (void)option_cap;
    (void)timed_out;
    (void)replaced;
    (void)cancelled;
    return false;
}
bool cyd_prompt_cancel(uint32_t prompt_id, bool from_lvgl) {
    (void)prompt_id;
    (void)from_lvgl;
    return false;
}
bool cyd_prompt_snapshot(cyd_prompt_t *out) {
    (void)out;
    return false;
}
bool cyd_events_to_json(uint32_t after, uint32_t since, char *out, size_t cap, uint32_t *next_seq) {
    (void)after;
    (void)since;
    (void)out;
    (void)cap;
    (void)next_seq;
    return true;
}
void cyd_presence_set(const char *agent, const char *state, const char *detail) {
    (void)agent;
    (void)state;
    (void)detail;
}
const char *cyd_wifi_ip_string(void) { return "192.168.1.50"; }
const char *cyd_wifi_hostname(void) { return "cyd4agents"; }
const char *cyd_wifi_ssid(void) { return "Home \"Net\""; }
size_t heap_caps_get_free_size(uint32_t caps) {
    (void)caps;
    return 12345;
}
size_t heap_caps_get_largest_free_block(uint32_t caps) {
    (void)caps;
    return 6789;
}

static cyd_api_result_t status(char *out, size_t cap, char *err, size_t err_cap) {
    return cyd_api_call("device_status", "{}", 2, out, cap, err, err_cap);
}

// --- help ---------------------------------------------------------------------------------------
// mcp.c calls cyd_api_call() into a malloc(4096) result buffer (firmware/main/net/mcp.c), so a guide
// that outgrew 4096 would answer -32603 or lose its tail. The rows guide is the big one: the full
// 9-row-type table an agent asks for when it wants to know what it can draw.
#define HELP_CAP 4096

static int count_char(const char *text, char wanted) {
    int seen = 0;
    for (const char *p = text; *p != '\0'; p++) {
        if (*p == wanted) seen++;
    }
    return seen;
}

static cyd_api_result_t help_section(const char *section, char *out, size_t cap, char *err,
                                     size_t err_cap) {
    char args[48];
    const int len = snprintf(args, sizeof(args), "{\"section\":\"%s\"}", section);
    return cyd_api_call("help", args, (size_t)len, out, cap, err, err_cap);
}

int main(void) {
    char out[1024];
    char err[128];

    stub_reset_clock();
    stub_advance_us(93LL * 1000000LL);
    cyd_model_init();
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");

    CHECK_EQ_INT(status(out, sizeof(out), err, sizeof(err)), CYD_API_OK);
    CHECK_CONTAINS(out, "\"fw\":\"" CYD_FW_VERSION "\"");
    CHECK_CONTAINS(out, "\"ip\":\"192.168.1.50\"");
    CHECK_CONTAINS(out, "\"hostname\":\"cyd4agents\"");
    CHECK_CONTAINS(out, "\"ssid\":\"Home \\\"Net\\\"\"");  // escaped, still valid JSON
    CHECK_CONTAINS(out, "\"uptimeSec\":93");
    CHECK_CONTAINS(out, "\"heap\":12345");
    CHECK_CONTAINS(out, "\"freeBlock\":6789");
    CHECK_CONTAINS(out, "\"wifi\":true");
    CHECK_CONTAINS(out, "\"ha\":false");  // no HA HTTP call has succeeded yet
    CHECK_CONTAINS(out, "\"haUrl\":\"http://192.168.1.10:8123\"");
    CHECK_CONTAINS(out, "\"rev\":0");
    CHECK_CONTAINS(out, "\"pendingPrompt\":null");
    CHECK_CONTAINS(out, "\"time\":0"); // clock not synced yet
    CHECK_CONTAINS(out, "\"synced\":false");
    CHECK_CONTAINS(out, "\"tzOffsetMin\":0");
    CHECK_NOT_CONTAINS(out, "tok");

    // ha tracks the last HA HTTP call, not a bound row.
    extern void stub_http_reset(void);
    extern void stub_http_set_response(const char *body, int status_code,
                                       esp_err_t perform_result);
    stub_http_reset();
    stub_http_set_response("{\"state\":\"on\"}", 200, ESP_OK);
    char state[48];
    CHECK_EQ_INT(cyd_ha_get_state("light.desk_light", state, sizeof(state)), ESP_OK);
    CHECK_EQ_INT(status(out, sizeof(out), err, sizeof(err)), CYD_API_OK);
    CHECK_CONTAINS(out, "\"ha\":true");


    // Every help section is built into the same 4096-byte result buffer an MCP tools/call uses.
    static const char *const sections[] = {"all",   "rows",  "screen",  "actions",
                                          "tools", "client", "auth"};
    char guide[HELP_CAP];
    for (size_t i = 0; i < sizeof(sections) / sizeof(sections[0]); i++) {
        memset(guide, 0, sizeof(guide));
        CHECK_EQ_INT(help_section(sections[i], guide, sizeof(guide), err, sizeof(err)), CYD_API_OK);
        CHECK(strlen(guide) > 0);
        CHECK(strlen(guide) + 1 < sizeof(guide));  // fits, so no truncation and no -32603
        CHECK_CONTAINS(guide, "\"guide\":\"");
        // No-double-quote convention: the 8 structural quotes are all the result may contain, so the
        // guide is emitted unescaped and the tool-result JSON stays valid.
        CHECK_EQ_INT(count_char(guide, '"'), 8);
        // Newlines are the two-byte \\n sequence, never a raw control character in the JSON string.
        CHECK(strchr(guide, '\n') == NULL);
    }

    // The rows section is the full 11-type reference: every type named, with the tap behaviour an
    // agent needs to choose between them.
    CHECK_EQ_INT(help_section("rows", guide, sizeof(guide), err, sizeof(err)), CYD_API_OK);
    CHECK_CONTAINS(guide, "\"section\":\"rows\"");
    static const char *const types[] = {"status",  "action",  "toggle", "stepper", "divider",
                                        "climate", "multi_status", "scene_bar", "message",
                                        "entity",  "timer", "clock"};
    for (size_t i = 0; i < sizeof(types) / sizeof(types[0]); i++) {
        CHECK_CONTAINS(guide, types[i]);
    }
    CHECK_CONTAINS(guide, "thermostat sheet");   // climate tap
    CHECK_CONTAINS(guide, "scene.turn_on");      // scene_bar tap
    CHECK_CONTAINS(guide, "row_update");         // message text patch
    CHECK_CONTAINS(guide, "entity");             // generic HA entity row
    CHECK(strlen(guide) < sizeof(guide));

    // alert {at}: scheduling needs a synced clock, at most 24 h ahead; a time already due shows
    // now; a negative epoch is refused.
    {
        char aout[64];
        extern void stub_set_epoch(uint32_t epoch);
        stub_set_epoch(0);
        static const char *const unsynced = "{\"title\":\"T\",\"at\":1709000000}";
        CHECK_EQ_INT(cyd_api_call("alert", unsynced, strlen(unsynced), aout, sizeof(aout), err,
                                  sizeof(err)),
                     CYD_API_BAD_REQUEST);
        CHECK_CONTAINS(err, "synchronised clock");
        stub_set_epoch(1709000000u);
        static const char *const far = "{\"title\":\"T\",\"at\":1710000000}";
        CHECK_EQ_INT(cyd_api_call("alert", far, strlen(far), aout, sizeof(aout), err, sizeof(err)),
                     CYD_API_BAD_REQUEST);
        CHECK_CONTAINS(err, "too far ahead");
        static const char *const soon = "{\"title\":\"T\",\"at\":1709000100}";
        CHECK_EQ_INT(cyd_api_call("alert", soon, strlen(soon), aout, sizeof(aout), err, sizeof(err)),
                     CYD_API_OK);
        CHECK_CONTAINS(aout, "\"id\":");
        static const char *const negative = "{\"title\":\"T\",\"at\":-5}";
        CHECK_EQ_INT(cyd_api_call("alert", negative, strlen(negative), aout, sizeof(aout), err,
                                  sizeof(err)),
                     CYD_API_BAD_REQUEST);
        static const char *const past = "{\"title\":\"T\",\"at\":1708000000}";
        CHECK_EQ_INT(cyd_api_call("alert", past, strlen(past), aout, sizeof(aout), err, sizeof(err)),
                     CYD_API_OK);
        // device_status reports the synced wall clock while it is set.
        CHECK_EQ_INT(status(out, sizeof(out), err, sizeof(err)), CYD_API_OK);
        CHECK_CONTAINS(out, "\"time\":1709000000");
        CHECK_CONTAINS(out, "\"synced\":true");
        stub_set_epoch(0);
    }

    // display_config: empty args read the defaults; valid fields persist and echo back; invalid
    // ranges, half a quiet window, equal times and unknown themes are 400s that change nothing.
    {
        char dout[256];
        CHECK_EQ_INT(cyd_api_call("display_config", "{}", 2, dout, sizeof(dout), err, sizeof(err)),
                     CYD_API_OK);
        CHECK_CONTAINS(dout, "\"tzOffsetMin\":0");
        CHECK_CONTAINS(dout, "\"quiet\":false");
        CHECK_CONTAINS(dout, "\"quietFrom\":\"22:00\"");
        CHECK_CONTAINS(dout, "\"themeSchedule\":false");

        static const char *const set_ok =
            "{\"tzOffsetMin\":60,\"quietFrom\":\"22:00\",\"quietTo\":\"07:00\","
            "\"quietBrightness\":5,\"themeSchedule\":true,\"dayTheme\":\"paper\","
            "\"nightTheme\":\"contrast\"}";
        CHECK_EQ_INT(cyd_api_call("display_config", set_ok, strlen(set_ok), dout, sizeof(dout), err,
                                  sizeof(err)),
                     CYD_API_OK);
        CHECK_CONTAINS(dout, "\"tzOffsetMin\":60");
        CHECK_CONTAINS(dout, "\"quiet\":true");
        CHECK_CONTAINS(dout, "\"quietBrightness\":5");
        CHECK_CONTAINS(dout, "\"themeSchedule\":true");
        CHECK_CONTAINS(dout, "\"dayTheme\":\"paper\"");
        CHECK_CONTAINS(dout, "\"nightTheme\":\"contrast\"");

        // A negative UTC offset (Americas) is accepted and echoed.
        static const char *const west = "{\"tzOffsetMin\":-300}";
        CHECK_EQ_INT(cyd_api_call("display_config", west, strlen(west), dout, sizeof(dout), err,
                                  sizeof(err)),
                     CYD_API_OK);
        CHECK_CONTAINS(dout, "\"tzOffsetMin\":-300");

        static const char *const bad_args[] = {
            "{\"tzOffsetMin\":900}",
            "{\"tzOffsetMin\":-800}",
            "{\"quietBrightness\":101}",
            "{\"quietBrightness\":-1}",
            "{\"quietFrom\":\"22:00\"}",              // quietTo missing
            "{\"quietTo\":\"07:00\"}",                // quietFrom missing
            "{\"quietFrom\":\"24:00\",\"quietTo\":\"07:00\"}",
            "{\"quietFrom\":\"22:00\",\"quietTo\":\"22:00\"}",
            "{\"dayTheme\":\"neon\"}",
            "{\"nightTheme\":\"neon\"}",
            "{\"tzOffsetMin\":\"60\"}",        // wrong type is a 400, never a silent no-op
            "{\"quiet\":\"yes\"}",
            "{\"quietBrightness\":true}",
            "{\"themeSchedule\":1}",
            "{\"dayTheme\":5}",
            "{\"quietFrom\":22,\"quietTo\":\"07:00\"}",
            "{\"quietFrom\":\"22:00\",\"quietTo\":7}",
        };
        for (size_t i = 0; i < sizeof(bad_args) / sizeof(bad_args[0]); i++) {
            CHECK_EQ_INT(cyd_api_call("display_config", bad_args[i], strlen(bad_args[i]), dout,
                                      sizeof(dout), err, sizeof(err)),
                         CYD_API_BAD_REQUEST);
        }
        // Disabling quiet keeps the stored window but turns the policy off.
        static const char *const off = "{\"quiet\":false}";
        CHECK_EQ_INT(cyd_api_call("display_config", off, strlen(off), dout, sizeof(dout), err,
                                  sizeof(err)),
                     CYD_API_OK);
        CHECK_CONTAINS(dout, "\"quiet\":false");
        CHECK_CONTAINS(dout, "\"quietFrom\":\"22:00\"");
    }

    // ha_entities: the domain whitelist is enforced before any request, and a whitelisted domain
    // returns the fixed-template list.
    {
        char ents[1024];
        static const char *const bad = "{\"domain\":\"climate\"}";
        CHECK_EQ_INT(cyd_api_call("ha_entities", bad, strlen(bad), ents, sizeof(ents), err,
                                 sizeof(err)),
                     CYD_API_BAD_REQUEST);
        CHECK_CONTAINS(err, "unsupported domain");
        static const char *const ok = "{\"domain\":\"light\",\"limit\":1}";
        stub_http_reset();
        stub_http_set_response("light.desk|on|Desk lamp\nlight.floor|off|Floor\n", 200, ESP_OK);
        CHECK_EQ_INT(cyd_api_call("ha_entities", ok, strlen(ok), ents, sizeof(ents), err,
                                 sizeof(err)),
                     CYD_API_OK);
        CHECK_CONTAINS(ents, "\"entity\":\"light.desk\"");
        CHECK_NOT_CONTAINS(ents, "light.floor");  // limit=1
    }

    // M8: a failed bound-entity snapshot allocation is a structured 503 with a memory message, not a
    // valid empty array an agent would read as "no bound entities".
    {
        extern void cyd_ha_test_fail_states_snapshot(bool);
        char hs[512];
        cyd_model_init();
        cyd_ha_test_set("http://192.168.1.10:8123", "tok");
        cyd_ha_test_fail_states_snapshot(true);
        CHECK_EQ_INT(cyd_api_call("ha_states", "{}", 2, hs, sizeof(hs), err, sizeof(err)),
                     CYD_API_UNAVAILABLE);
        CHECK_CONTAINS(err, "out of memory reading bound entities");
        cyd_ha_test_fail_states_snapshot(false);
        // A genuinely empty screen is still a success with an empty array.
        CHECK_EQ_INT(cyd_api_call("ha_states", "{}", 2, hs, sizeof(hs), err, sizeof(err)),
                     CYD_API_OK);
        CHECK_STR(hs, "[]");
    }

    // The whole guide points at the full table instead of repeating it, and an unknown section falls
    // back to it rather than erroring.
    CHECK_EQ_INT(help_section("all", guide, sizeof(guide), err, sizeof(err)), CYD_API_OK);
    CHECK_CONTAINS(guide, "\"section\":\"all\"");
    CHECK_CONTAINS(guide, "help section=rows");
    CHECK_EQ_INT(help_section("bogus", guide, sizeof(guide), err, sizeof(err)), CYD_API_OK);
    CHECK_CONTAINS(guide, "\"section\":\"all\"");


    // screen_edit (the small-body path for a chunking client): a real change returns
    // {rev,changed:true,rows}, persists the screen document and redraws; an edit that changes
    // nothing does neither, and a bad edit is a 400 with the row/field named.
    {
        g_store_ready = true;
        g_store_saves = 0;
        const char *edit =
            "{\"title\":\"Den\",\"set\":[{\"id\":\"a\",\"type\":\"status\",\"label\":\"A\","
            "\"value\":\"21.5 \\u00b0C\",\"unit\":\"\"}]}";
        CHECK_EQ_INT(cyd_api_call("screen_edit", edit, strlen(edit), out, sizeof(out), err,
                                  sizeof(err)),
                     CYD_API_OK);
        CHECK_CONTAINS(out, "\"changed\":true");
        CHECK_CONTAINS(out, "\"rows\":1");
        CHECK_EQ_INT(g_store_saves, 1);
        // The degree arrived as a JSON \u escape and was persisted as UTF-8 (C2 B0), which is what
        // the baked font needs to draw °C instead of ?C.
        CHECK_CONTAINS(g_store_doc, "\"value\":\"21.5 \xC2\xB0" "C\"");
        CHECK_CONTAINS(g_store_doc, "\"title\":\"Den\"");

        const uint32_t rev_after = cyd_model_rev();
        CHECK_EQ_INT(cyd_api_call("screen_edit", edit, strlen(edit), out, sizeof(out), err,
                                  sizeof(err)),
                     CYD_API_OK);
        CHECK_CONTAINS(out, "\"changed\":false");
        CHECK_EQ_INT(cyd_model_rev(), rev_after); // no rev churn
        CHECK_EQ_INT(g_store_saves, 1);           // and no SPIFFS write

        const char *bad = "{\"delete\":[\"nope\"]}";
        CHECK_EQ_INT(cyd_api_call("screen_edit", bad, strlen(bad), out, sizeof(out), err,
                                  sizeof(err)),
                     CYD_API_BAD_REQUEST);
        CHECK_CONTAINS(err, "unknown row id");
        CHECK_EQ_INT(g_store_saves, 1);
    }


    TEST_SUMMARY();
}
