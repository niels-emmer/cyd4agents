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

// A parsed tools/call. `arguments` points into the request body and is valid only while that body is.
typedef struct {
    char id[64];
    char name[40];
    const char *arguments;
    size_t arguments_len;
} cyd_mcp_call_t;

// Receives one piece of a streamed response. Pieces concatenate into the HTTP body.
typedef void (*cyd_mcp_emit_fn)(void *ctx, const char *data, size_t len);

// Parses the body once and returns true for a well-formed, non-notification tools/call of any tool.
bool cyd_mcp_tool_call(const char *body, size_t len, cyd_mcp_call_t *call);

// As above, narrowed to the two tools whose implementation blocks on a human (ask, wait_for_answer).
bool cyd_mcp_deferred_call(const char *body, size_t len, cyd_mcp_call_t *call);

// True for a well-formed, non-notification tools/list request; writes its JSON-valid id into `id`.
// Lets the transport stream the listing without ever building it in a buffer.
bool cyd_mcp_is_tools_list(const char *body, size_t len, char *id, size_t id_cap);

// The static tools/list body (`{"tools":[...]}`), with its length. Read-only rodata, never copied.
const char *cyd_mcp_tools_json(size_t *len);

// Runs one tools/call and writes the full JSON-RPC response exactly as cyd_mcp_handle() would.
// Shared by the synchronous dispatcher and the deferred task so both surfaces produce one shape.
int cyd_mcp_tool_response(const char *id, const char *name, const char *arguments,
                          size_t arguments_len, char *out, size_t cap);

// Streams one tools/call result through `emit`; the only heap allocation is the 4 KB tool-result
// buffer. `ok` (optional) reports whether the tool succeeded.
int cyd_mcp_tool_stream(const cyd_mcp_call_t *call, cyd_mcp_emit_fn emit, void *ctx, bool *ok);
