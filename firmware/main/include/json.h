// A bounded JSON cursor for the documents the device reads: screen documents, MCP arguments and
// Home Assistant states. Not a tree: the device has ~35 KB of free heap, so callers walk the text in
// place and fill fixed-size fields. Nothing allocates and nothing recurses deeply.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    const char *p;
    const char *end;
} cyd_json_t;

void cyd_json_init(cyd_json_t *json, const char *text, size_t len);

char cyd_json_peek(cyd_json_t *json);
bool cyd_json_eat(cyd_json_t *json, char c);

// Reads a string value. `out` may be NULL to discard it; a truncated result is still consumed whole.
bool cyd_json_string(cyd_json_t *json, char *out, size_t cap);

// Reads an integer value (no exponent, no fraction). Saturates rather than overflowing.
bool cyd_json_int(cyd_json_t *json, long *out);

// Reads any JSON number (integer or fraction) as a double. No exponent support.
bool cyd_json_number(cyd_json_t *json, double *out);

bool cyd_json_bool(cyd_json_t *json, bool *out);

// Skips one complete value of any kind, including nested objects and arrays.
bool cyd_json_skip(cyd_json_t *json);

// Reads an object member name and its colon. Callers must then consume or skip the value.
bool cyd_json_member(cyd_json_t *json, char *name, size_t cap);

// Captures the raw span of one value (used to forward an arbitrary `data` object to HA).
bool cyd_json_raw(cyd_json_t *json, const char **start, size_t *len);
