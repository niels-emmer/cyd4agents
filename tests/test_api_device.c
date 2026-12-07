// device_status (/api/device) shape: the WiFi SSID, uptimeSec and HA URL are added, the HA token is
// never present, and the existing fields keep their names and types. The whole tool is driven
// through cyd_api_call(), so the real format string is what is under test.
#include <stdint.h>
#include <string.h>

#include "api.h"
#include "board.h"  // CYD_FW_VERSION, so a version bump does not break this test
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
bool cyd_events_to_json(uint32_t after, char *out, size_t cap, uint32_t *next_seq) {
    (void)after;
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
    CHECK_CONTAINS(out, "\"ssid\":\"Home \\\"Net\\\"\"");  // escaped, still valid JSON
    CHECK_CONTAINS(out, "\"uptimeSec\":93");
    CHECK_CONTAINS(out, "\"heap\":12345");
    CHECK_CONTAINS(out, "\"freeBlock\":6789");
    CHECK_CONTAINS(out, "\"wifi\":true");
    CHECK_CONTAINS(out, "\"ha\":false");  // no HA HTTP call has succeeded yet
    CHECK_CONTAINS(out, "\"haUrl\":\"http://192.168.1.10:8123\"");
    CHECK_CONTAINS(out, "\"rev\":0");
    CHECK_CONTAINS(out, "\"pendingPrompt\":null");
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
