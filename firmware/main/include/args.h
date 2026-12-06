#pragma once

#include <stdbool.h>
#include <stddef.h>

// Minimal lookups in a top-level JSON object of MCP/REST arguments.
bool args_find(const char *json, size_t len, const char *key, const char **start, size_t *span);
bool args_string(const char *json, size_t len, const char *key, char *out, size_t cap);
bool args_int(const char *json, size_t len, const char *key, long *out);
bool args_bool(const char *json, size_t len, const char *key, bool *out);
bool args_number(const char *json, size_t len, const char *key, double *out);
