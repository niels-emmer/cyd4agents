// Host test for the MCP dispatcher: the static tools/list must be complete, well-formed and within
// the response bound, and the protocol errors must be the documented ones. No HTTP stack is needed;
// this compiles the real mcp.c with a stub cyd_api_call.
#include "test.h"

#include <stdio.h>
#include <string.h>

#include "api.h"
#include "mcp.h"
#include "status/status.h"

// The dispatcher only calls this for tools/call; tools/list never touches it.
cyd_api_result_t cyd_api_call(const char *tool, const char *args, size_t len, char *out, size_t cap,
                              char *err, size_t err_cap) {
    (void)tool;
    (void)args;
    (void)len;
    (void)err;
    (void)err_cap;
    snprintf(out, cap, "{\"ok\":true}");
    return CYD_API_OK;
}

// mcp.c flashes the LED on an authenticated tools/call; that hook is a no-op on the host.
void cyd_status_note_agent_call(void) {}

static int count_occurrences(const char *haystack, const char *needle) {
    int count = 0;
    const char *p = haystack;
    while ((p = strstr(p, needle)) != NULL) {
        count++;
        p += strlen(needle);
    }
    return count;
}

int main(void) {
    char out[20000];

#define MCP_CALL(request) cyd_mcp_handle((request), strlen(request), out, sizeof(out))

    int status = MCP_CALL(
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
    CHECK_EQ_INT(status, 200);
    CHECK(strstr(out, "\"protocolVersion\":\"2025-06-18\"") != NULL);
    CHECK(strstr(out, "\"name\":\"cyd4agents\"") != NULL);

    // The self-describing listing: 18 tools, every name present, and it fits RESP_MAX (16 KB).
    status = MCP_CALL("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}");
    CHECK_EQ_INT(status, 200);
    CHECK(strlen(out) < 16384);
    CHECK_EQ_INT(count_occurrences(out, "\"name\":\""), 18);
    const char *required[] = {"screen_get", "screen_set", "row_update", "alert", "dismiss",
                              "ask", "wait_for_answer", "cancel_prompt", "events_get", "presence",
                              "ha_states", "ha_call", "ha_scenes", "ha_config_get", "ha_config_set",
                              "device_status", "set_brightness", "help"};
    for (size_t i = 0; i < sizeof(required) / sizeof(required[0]); i++) {
        char needle[64];
        snprintf(needle, sizeof(needle), "\"name\":\"%s\"", required[i]);
        CHECK(strstr(out, needle) != NULL);
    }
    // The screen document and ask.options schemas are real, not empty objects.
    CHECK(strstr(out, "\"rows\"") != NULL);
    CHECK(strstr(out, "\"stepper\"") != NULL);
    CHECK(strstr(out, "\"options\"") != NULL);
    CHECK(strstr(out, "\"maxItems\":4") != NULL);

    status = MCP_CALL(
        "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"screen_get\","
        "\"arguments\":{}}}");
    CHECK_EQ_INT(status, 200);
    CHECK(strstr(out, "\"isError\":false") != NULL);
    CHECK(strstr(out, "{\\\"ok\\\":true}") != NULL);

    status = MCP_CALL("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"nope\"}");
    CHECK_EQ_INT(status, 200);
    CHECK(strstr(out, "-32601") != NULL);

#undef MCP_CALL
    TEST_SUMMARY();
}
