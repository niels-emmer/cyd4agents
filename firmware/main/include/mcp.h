#pragma once

#include <stddef.h>

// Handles one JSON-RPC 2.0 request body. Writes the HTTP response body into `out` and returns the
// HTTP status to send (202 with an empty body for notifications).
int cyd_mcp_handle(const char *body, size_t len, char *out, size_t cap);
