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
