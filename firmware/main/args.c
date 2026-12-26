#include "args.h"

#include <string.h>

#include "json.h"

bool args_find(const char *json, size_t len, const char *key, const char **start, size_t *span) {
    cyd_json_t cursor;
    cyd_json_init(&cursor, json, len);
    if (!cyd_json_eat(&cursor, '{')) {
        return false;
    }
    if (cyd_json_eat(&cursor, '}')) {
        return false;
    }
    do {
        char name[32];
        if (!cyd_json_member(&cursor, name, sizeof(name))) {
            return false;
        }
        if (strcmp(name, key) == 0) {
            return cyd_json_raw(&cursor, start, span);
        }
        if (!cyd_json_skip(&cursor)) {
            return false;
        }
    } while (cyd_json_eat(&cursor, ','));
    return false;
}

bool args_has(const char *json, size_t len, const char *key) {
    const char *start = NULL;
    size_t span = 0;
    return args_find(json, len, key, &start, &span);
}

bool args_string(const char *json, size_t len, const char *key, char *out, size_t cap) {
    const char *start = NULL;
    size_t span = 0;
    if (!args_find(json, len, key, &start, &span)) {
        return false;
    }
    cyd_json_t cursor;
    cyd_json_init(&cursor, start, span);
    return cyd_json_string(&cursor, out, cap);
}

bool args_int(const char *json, size_t len, const char *key, long *out) {
    const char *start = NULL;
    size_t span = 0;
    if (!args_find(json, len, key, &start, &span)) {
        return false;
    }
    cyd_json_t cursor;
    cyd_json_init(&cursor, start, span);
    return cyd_json_int(&cursor, out);
}

bool args_bool(const char *json, size_t len, const char *key, bool *out) {
    const char *start = NULL;
    size_t span = 0;
    if (!args_find(json, len, key, &start, &span)) {
        return false;
    }
    cyd_json_t cursor;
    cyd_json_init(&cursor, start, span);
    return cyd_json_bool(&cursor, out);
}

bool args_number(const char *json, size_t len, const char *key, double *out) {
    const char *start = NULL;
    size_t span = 0;
    if (!args_find(json, len, key, &start, &span)) {
        return false;
    }
    cyd_json_t cursor;
    cyd_json_init(&cursor, start, span);
    return cyd_json_number(&cursor, out);
}
