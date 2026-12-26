#pragma once

#include <stdbool.h>
#include <stddef.h>

// Minimal lookups in a top-level JSON object of MCP/REST arguments.
bool args_find(const char *json, size_t len, const char *key, const char **start, size_t *span);
// True when the object carries `key` at all (whatever its type), so a caller can tell "absent"
// from "present but the wrong type".
bool args_has(const char *json, size_t len, const char *key);
bool args_string(const char *json, size_t len, const char *key, char *out, size_t cap);
bool args_int(const char *json, size_t len, const char *key, long *out);
bool args_bool(const char *json, size_t len, const char *key, bool *out);
bool args_number(const char *json, size_t len, const char *key, double *out);
