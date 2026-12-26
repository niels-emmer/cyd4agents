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
static int g_api_calls;
cyd_api_result_t cyd_api_call(const char *tool, const char *args, size_t len, char *out, size_t cap,
                              char *err, size_t err_cap) {
    (void)tool;
    (void)args;
    (void)len;
    (void)err;
    (void)err_cap;
    g_api_calls++;
    snprintf(out, cap, "{\"ok\":true}");
    return CYD_API_OK;
}

// The real list lives in api.c, which is not linked here. Mirror it so an escaped name that decodes
// to a heavy tool is recognised exactly as on the device.
bool cyd_tool_is_heavy(const char *tool) {
    return tool != NULL &&
           (strcmp(tool, "screen_set") == 0 || strcmp(tool, "screen_edit") == 0 ||
            strcmp(tool, "row_update") == 0 || strcmp(tool, "ha_states") == 0 ||
            strcmp(tool, "ha_call") == 0 || strcmp(tool, "ha_scenes") == 0 ||
            strcmp(tool, "ha_config_set") == 0);
}

// A controllable guard: the F-1 test denies admission and asserts the tool never ran.
static bool g_guard_deny;
bool cyd_heap_guard_admit(const char *operation) {
    (void)operation;
    return !g_guard_deny;
}
const char *cyd_heap_guard_error(void) { return "insufficient memory (heap guard)"; }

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

// Collects streamed response pieces so a stream can be compared with the buffer path.
typedef struct {
    char *out;
    size_t cap;
    size_t used;
} sink_t;

static void sink_emit(void *ctx, const char *data, size_t len) {
    sink_t *sink = (sink_t *)ctx;
    if (sink->used + len >= sink->cap) return;
    memcpy(sink->out + sink->used, data, len);
    sink->used += len;
    sink->out[sink->used] = '\0';
}

static void check_deferred(const char *request, bool expect, const char *expect_id,
                           const char *expect_name, const char *expect_args, size_t expect_args_len) {
    cyd_mcp_call_t call;
    const bool got = cyd_mcp_deferred_call(request, strlen(request), &call);
    CHECK_EQ_INT(got, expect);
    if (!expect || !got) return;
    CHECK(strcmp(call.id, expect_id) == 0);
    CHECK(strcmp(call.name, expect_name) == 0);
    CHECK_EQ_INT(call.arguments_len, expect_args_len);
    CHECK(call.arguments != NULL);
    if (call.arguments != NULL) CHECK(memcmp(call.arguments, expect_args, expect_args_len) == 0);
}

int main(void) {
    // The listing grew with display_config; the buffer path in tests just needs to hold it (the
    // firmware streams tools/list from rodata and allocates nothing).
    char out[26000];

#define MCP_CALL(request) cyd_mcp_handle((request), strlen(request), out, sizeof(out))

    int status = MCP_CALL(
        "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}");
    CHECK_EQ_INT(status, 200);
    CHECK(strstr(out, "\"protocolVersion\":\"2025-06-18\"") != NULL);
    CHECK(strstr(out, "\"name\":\"cyd4agents\"") != NULL);

    // The self-describing listing: 21 tools, every name present, and the buffer path can still hold
    // it (the firmware streams it instead of allocating 16 KB).
    status = MCP_CALL("{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/list\"}");
    CHECK_EQ_INT(status, 200);
    CHECK(strlen(out) < sizeof(out));
    CHECK_EQ_INT(count_occurrences(out, "\"name\":\""), 21);
    const char *required[] = {
        "screen_get",     "screen_set",     "screen_edit",    "row_update",     "alert",
        "dismiss",        "ask",            "wait_for_answer", "cancel_prompt", "events_get",
        "presence",       "ha_states",      "ha_call",        "ha_scenes",      "ha_entities",
        "ha_config_get",  "ha_config_set",  "device_status",  "set_brightness", "display_config",
        "help"};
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
    // screen_edit self-describes its set/delete/clear members and the chunked workaround.
    CHECK(strstr(out, "\"delete\"") != NULL);
    CHECK(strstr(out, "\"clear\"") != NULL);
    CHECK(strstr(out, "chunked") != NULL);
    // The dashboard row types and the new device_status fields are self-described.
    CHECK(strstr(out, "\"climate\"") != NULL);
    CHECK(strstr(out, "\"multi_status\"") != NULL);
    CHECK(strstr(out, "\"scene_bar\"") != NULL);
    CHECK(strstr(out, "\"message\"") != NULL);
    CHECK(strstr(out, "\"current_value\"") != NULL);
    CHECK(strstr(out, "\"sender\"") != NULL);
    CHECK(strstr(out, "uptimeSec") != NULL);
    CHECK(strstr(out, "haUrl") != NULL);
    CHECK(strstr(out, "hostname") != NULL);
    // display_config self-describes its fields (quiet window, brightness, themes, UTC offset).
    CHECK(strstr(out, "\"tzOffsetMin\"") != NULL);
    CHECK(strstr(out, "\"quietFrom\"") != NULL);
    CHECK(strstr(out, "\"quietBrightness\"") != NULL);
    CHECK(strstr(out, "\"nightTheme\"") != NULL);
    CHECK(strstr(out, "\"timer\"") != NULL);
    CHECK(strstr(out, "\"clock\"") != NULL);
    CHECK(strstr(out, "\"showDate\"") != NULL);
    CHECK(strstr(out, "synced") != NULL);

    status = MCP_CALL(
        "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"screen_get\","
        "\"arguments\":{}}}");
    CHECK_EQ_INT(status, 200);
    CHECK(strstr(out, "\"isError\":false") != NULL);
    CHECK(strstr(out, "{\\\"ok\\\":true}") != NULL);

    status = MCP_CALL("{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"nope\"}");
    CHECK_EQ_INT(status, 200);
    CHECK(strstr(out, "-32601") != NULL);

    // --- F16: only ask/wait_for_answer defer, and the parser copies nothing out of the body -------
    CHECK(cyd_mcp_tool_defers("ask"));
    CHECK(cyd_mcp_tool_defers("wait_for_answer"));
    CHECK(!cyd_mcp_tool_defers("cancel_prompt"));
    CHECK(!cyd_mcp_tool_defers("events_get"));
    CHECK(!cyd_mcp_tool_defers("help"));
    CHECK(!cyd_mcp_tool_defers(NULL));

    check_deferred(
        "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"ask\","
        "\"arguments\":{\"question\":\"Q?\",\"options\":[{\"id\":\"yes\",\"label\":\"Yes\"}]}}}",
        true, "7", "ask", "{\"question\":\"Q?\",\"options\":[{\"id\":\"yes\",\"label\":\"Yes\"}]}",
        strlen("{\"question\":\"Q?\",\"options\":[{\"id\":\"yes\",\"label\":\"Yes\"}]}"));
    // A string id is echoed raw, quotes included, exactly as the synchronous path does.
    check_deferred(
        "{\"jsonrpc\":\"2.0\",\"method\":\"tools/call\",\"params\":{\"name\":\"wait_for_answer\","
        "\"arguments\":{\"promptId\":3,\"timeoutMs\":1000}},\"id\":\"abc\"}",
        true, "\"abc\"", "wait_for_answer", "{\"promptId\":3,\"timeoutMs\":1000}",
        strlen("{\"promptId\":3,\"timeoutMs\":1000}"));
    // Omitted arguments default to the empty object.
    check_deferred(
        "{\"jsonrpc\":\"2.0\",\"id\":8,\"method\":\"tools/call\",\"params\":{\"name\":\"ask\"}}", true,
        "8", "ask", "{}", 2);
    // Every other method/tool stays synchronous, including a notification and a null id.
    check_deferred(
        "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"cancel_prompt\","
        "\"arguments\":{\"promptId\":7}}}",
        false, "", "", "", 0);
    check_deferred("{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/list\"}", false, "", "", "", 0);
    check_deferred(
        "{\"jsonrpc\":\"2.0\",\"method\":\"tools/call\",\"params\":{\"name\":\"ask\","
        "\"arguments\":{}}}",
        false, "", "", "", 0);
    check_deferred(
        "{\"jsonrpc\":\"2.0\",\"id\":null,\"method\":\"tools/call\",\"params\":{\"name\":\"ask\","
        "\"arguments\":{}}}",
        false, "", "", "", 0);
    check_deferred("{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":", false, "",
                   "", "", 0);

    // The deferred task and the synchronous dispatcher must produce byte-identical envelopes.
    {
        char direct[1024];
        const char *request =
            "{\"jsonrpc\":\"2.0\",\"id\":11,\"method\":\"tools/call\",\"params\":{\"name\":\"ask\","
            "\"arguments\":{}}}";
        CHECK_EQ_INT(cyd_mcp_tool_response("11", "ask", "{}", 2, direct, sizeof(direct)), 200);
        CHECK_EQ_INT(cyd_mcp_handle(request, strlen(request), out, sizeof(out)), 200);
        CHECK(strcmp(direct, out) == 0);
        CHECK(strstr(direct, "\"isError\":false") != NULL);
    }

    // The transport streams rather than buffering the reply. tools/list is served straight from
    // rodata, and a streamed tools/call must emit exactly the bytes the buffer path produced.
    {
        size_t tools_len = 0;
        const char *tools = cyd_mcp_tools_json(&tools_len);
        CHECK(tools != NULL);
        CHECK(tools_len > 14000);
        CHECK(tools[0] == '{');
        CHECK(tools[tools_len - 2] == ']');
        CHECK(tools[tools_len - 1] == '}');

        const char *list = "{\"jsonrpc\":\"2.0\",\"id\":\"L\",\"method\":\"tools/list\"}";
        char list_id[64];
        CHECK(cyd_mcp_is_tools_list(list, strlen(list), list_id, sizeof(list_id)));
        CHECK(strcmp(list_id, "\"L\"") == 0);
        const char *call_req =
            "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":{\"name\":\"help\"}}";
        CHECK(!cyd_mcp_is_tools_list(call_req, strlen(call_req), list_id, sizeof(list_id)));
        // A notification has no id (cyd_mcp_handle answers 202) and must not take the stream path.
        const char *note = "{\"jsonrpc\":\"2.0\",\"method\":\"tools/list\"}";
        CHECK(!cyd_mcp_is_tools_list(note, strlen(note), list_id, sizeof(list_id)));

        // Any tool parses, not only the two that defer.
        cyd_mcp_call_t call;
        const char *help_req =
            "{\"jsonrpc\":\"2.0\",\"id\":12,\"method\":\"tools/call\",\"params\":{\"name\":\"help\","
            "\"arguments\":{\"section\":\"rows\"}}}";
        CHECK(cyd_mcp_tool_call(help_req, strlen(help_req), &call));
        CHECK(!cyd_mcp_deferred_call(help_req, strlen(help_req), &call));
        CHECK(strcmp(call.id, "12") == 0);
        CHECK(strcmp(call.name, "help") == 0);

        char streamed[8000];
        sink_t sink = {streamed, sizeof(streamed), 0};
        streamed[0] = '\0';
        bool ok = false;
        CHECK_EQ_INT(cyd_mcp_tool_stream(&call, sink_emit, &sink, &ok), 200);
        CHECK(ok);
        CHECK_EQ_INT(cyd_mcp_handle(help_req, strlen(help_req), out, sizeof(out)), 200);
        CHECK(strcmp(streamed, out) == 0);
        CHECK(strstr(streamed, "\"isError\":false") != NULL);
    }

    // --- F-1: an escaped heavy tool name cannot bypass the heap guard --------------------------
    // `screen\u005fset` decodes to `screen_set`, so the transport's literal quoted-name scan misses
    // it. The decoded-name check in mcp.c must refuse before cyd_api_call runs.
    {
        const char *escaped =
            "{\"jsonrpc\":\"2.0\",\"id\":21,\"method\":\"tools/call\",\"params\":{\"name\":"
            "\"screen\\u005fset\",\"arguments\":{\"screen\":{\"rows\":[]}}}}";
        g_guard_deny = true;
        g_api_calls = 0;
        CHECK_EQ_INT(cyd_mcp_handle(escaped, strlen(escaped), out, sizeof(out)), 200);
        CHECK(strstr(out, "\"isError\":true") != NULL);
        CHECK(strstr(out, "insufficient memory (heap guard)") != NULL);
        CHECK_EQ_INT(g_api_calls, 0);

        // With headroom the same escaped call runs exactly once and succeeds.
        g_guard_deny = false;
        g_api_calls = 0;
        CHECK_EQ_INT(cyd_mcp_handle(escaped, strlen(escaped), out, sizeof(out)), 200);
        CHECK_EQ_INT(g_api_calls, 1);
        CHECK(strstr(out, "\"isError\":false") != NULL);
    }

#undef MCP_CALL
    TEST_SUMMARY();
}
