#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <string.h>

#include "args.h"

// Pure helpers for the HTTP layer, kept header-only so host tests can exercise them without the
// ESP-IDF server. httpd.c includes this file; nothing here allocates or touches the device.
//
// Constant-time string compare (F5). The lengths are compared first because a length mismatch is
// not secret — the header length is public on the wire — and a short-circuit on length would leak
// only that, never the token contents. Callers pass the exact byte lengths they want compared.
static inline bool cyd_ct_equal(const char *a, size_t alen, const char *b, size_t blen) {
    if (a == NULL || b == NULL) {
        return false;
    }
    if (alen != blen) {
        return false;
    }
    // volatile stops the compiler from turning the loop into an early-exit memcmp: every byte is
    // read and folded in, so the time taken does not depend on where the first mismatch is.
    volatile unsigned char diff = 0;
    for (size_t i = 0; i < alen; i++) {
        diff |= (unsigned char)((unsigned char)a[i] ^ (unsigned char)b[i]);
    }
    return diff == 0;
}

// Recognises an MCP tools/call for set_brightness and returns its integer percent (0..100 only).
// The transport uses this to mirror the value into NVS so the MCP tool persists like the REST
// route (F7) without changing api.c. Bounded lookups only; no allocation, no device access.
static inline bool cyd_mcp_brightness_percent(const char *body, size_t len, long *percent) {
    const char *params = NULL;
    size_t params_len = 0;
    if (!args_find(body, len, "params", &params, &params_len)) {
        return false;
    }
    char name[40];
    if (!args_string(params, params_len, "name", name, sizeof(name)) ||
        strcmp(name, "set_brightness") != 0) {
        return false;
    }
    const char *arguments = NULL;
    size_t arguments_len = 0;
    if (!args_find(params, params_len, "arguments", &arguments, &arguments_len)) {
        return false;
    }
    long value = -1;
    if (!args_int(arguments, arguments_len, "percent", &value) || value < 0 || value > 100) {
        return false;
    }
    *percent = value;
    return true;
}
