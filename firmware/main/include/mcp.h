#pragma once

#include <stdbool.h>
#include <stddef.h>

// The number of tools advertised by tools/list and by /.well-known/mcp.json. Kept in one place so
// the discovery document and the static listing cannot drift.
#define CYD_MCP_TOOL_COUNT 19

// Handles one JSON-RPC 2.0 request body. Writes the HTTP response body into `out` and returns the
// HTTP status to send (202 with an empty body for notifications).
int cyd_mcp_handle(const char *body, size_t len, char *out, size_t cap);

// True for a tools/call name whose implementation blocks on a human: `ask` and `wait_for_answer`.
// The transport dispatches those two off the esp_http_server worker; every other tool stays
// synchronous (I10, F16).
bool cyd_mcp_tool_defers(const char *name);

// A parsed tools/call that should run off the worker. `arguments` points into the request body and
// is valid only while that body is.
typedef struct {
    char id[64];
    char name[40];
    const char *arguments;
    size_t arguments_len;
} cyd_mcp_call_t;

// Parses the body once and returns true only for a well-formed, non-notification tools/call whose
// name defers. The caller copies what it needs before returning from the HTTP handler.
bool cyd_mcp_deferred_call(const char *body, size_t len, cyd_mcp_call_t *call);

// Runs one tools/call and builds the full JSON-RPC response exactly as cyd_mcp_handle() would.
// Shared by the synchronous dispatcher and the deferred task so both surfaces produce one shape.
int cyd_mcp_tool_response(const char *id, const char *name, const char *arguments,
                          size_t arguments_len, char *out, size_t cap);
