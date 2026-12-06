#pragma once

#include <stddef.h>

// The number of tools advertised by tools/list and by /.well-known/mcp.json. Kept in one place so
// the discovery document and the static listing cannot drift.
#define CYD_MCP_TOOL_COUNT 18

// Handles one JSON-RPC 2.0 request body. Writes the HTTP response body into `out` and returns the
// HTTP status to send (202 with an empty body for notifications).
int cyd_mcp_handle(const char *body, size_t len, char *out, size_t cap);
