#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    CYD_API_OK = 0,
    CYD_API_BAD_REQUEST,
    CYD_API_INTERNAL,
    CYD_API_UNAVAILABLE,
} cyd_api_result_t;

// One implementation for both the MCP tools and the REST mirror. `args` is a JSON object; `out`
// receives the tool's JSON result (the same text MCP wraps in a content block).
cyd_api_result_t cyd_api_call(const char *tool, const char *args, size_t len, char *out, size_t cap,
                              char *err, size_t err_cap);

// True for a tool that rebuilds the screen or makes a Home Assistant request, i.e. one the heap guard
// must admit before its bounded allocation. Reads (`screen_get`, `events_get`, `device_status`,
// `ha_config_get`, `help`) are never heavy.
bool cyd_tool_is_heavy(const char *tool);

// True when a JSON-RPC body is a tools/call for a heavy tool. The transport checks the heap guard with
// this *before* allocating its 16 KB response buffer, so the guard sees the heap the request starts
// with rather than double-counting the transport buffer.
bool cyd_body_calls_heavy_tool(const char *body);
