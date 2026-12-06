#include "json.h"

#include <string.h>

void cyd_json_init(cyd_json_t *json, const char *text, size_t len) {
    json->p = text;
    json->end = text + len;
}

static void skip_ws(cyd_json_t *json) {
    while (json->p < json->end) {
        const char c = *json->p;
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            json->p++;
            continue;
        }
        break;
    }
}

char cyd_json_peek(cyd_json_t *json) {
    skip_ws(json);
    return json->p < json->end ? *json->p : '\0';
}

bool cyd_json_eat(cyd_json_t *json, char c) {
    skip_ws(json);
    if (json->p >= json->end || *json->p != c) {
        return false;
    }
    json->p++;
    return true;
}

static int hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool read_escape(cyd_json_t *json, char *out, size_t cap, size_t *used) {
    if (json->p >= json->end) {
        return false;
    }
    const char c = *json->p++;
    char decoded = '\0';
    switch (c) {
        case '"':
        case '\\':
        case '/':
            decoded = c;
            break;
        case 'b':
            decoded = '\b';
            break;
        case 'f':
            decoded = '\f';
            break;
        case 'n':
            decoded = '\n';
            break;
        case 'r':
            decoded = '\r';
            break;
        case 't':
            decoded = '\t';
            break;
        case 'u': {
            unsigned value = 0;
            for (int i = 0; i < 4; i++) {
                if (json->p >= json->end) {
                    return false;
                }
                const int digit = hex_digit(*json->p++);
                if (digit < 0) {
                    return false;
                }
                value = (value << 4) | (uint32_t)digit;
            }
            if (value < 0x80) {
                decoded = (char)value;
            } else {
                // The shipped fonts are ASCII; a non-ASCII escape becomes '?' rather than broken
                // UTF-8 the renderer would draw as a box.
                decoded = '?';
            }
            break;
        }
        default:
            return false; // invalid escape
    }
    if (out != NULL && *used + 1 < cap) {
        out[*used] = decoded;
        (*used)++;
    }
    return true;
}

bool cyd_json_string(cyd_json_t *json, char *out, size_t cap) {
    if (!cyd_json_eat(json, '"')) {
        return false;
    }
    size_t used = 0;
    if (out != NULL && cap > 0) {
        out[0] = '\0';
    }
    while (json->p < json->end) {
        const char c = *json->p++;
        if (c == '"') {
            if (out != NULL && cap > 0) {
                out[used < cap ? used : cap - 1] = '\0';
            }
            return true;
        }
        if (c == '\\') {
            if (!read_escape(json, out, cap, &used)) {
                return false;
            }
            continue;
        }
        if ((unsigned char)c < 0x20) {
            return false;
        }
        if (out != NULL && used + 1 < cap) {
            out[used++] = c;
        }
    }
    return false;
}

bool cyd_json_int(cyd_json_t *json, long *out) {
    skip_ws(json);
    bool negative = false;
    if (json->p < json->end && (*json->p == '-' || *json->p == '+')) {
        negative = *json->p == '-';
        json->p++;
    }
    if (json->p >= json->end || *json->p < '0' || *json->p > '9') {
        return false;
    }
    long value = 0;
    while (json->p < json->end && *json->p >= '0' && *json->p <= '9') {
        const int digit = *json->p++ - '0';
        if (value > (2147483647L - digit) / 10) {
            value = 2147483647L;
        } else {
            value = value * 10 + digit;
        }
    }
    if (json->p < json->end && (*json->p == '.' || *json->p == 'e' || *json->p == 'E')) {
        return false;
    }
    *out = negative ? -value : value;
    return true;
}

bool cyd_json_number(cyd_json_t *json, double *out) {
    skip_ws(json);
    bool negative = false;
    if (json->p < json->end && (*json->p == '-' || *json->p == '+')) {
        negative = *json->p == '-';
        json->p++;
    }
    if (json->p >= json->end || *json->p < '0' || *json->p > '9') {
        return false;
    }
    double value = 0;
    while (json->p < json->end && *json->p >= '0' && *json->p <= '9') {
        value = value * 10 + (*json->p++ - '0');
    }
    if (json->p < json->end && *json->p == '.') {
        json->p++;
        double scale = 0.1;
        while (json->p < json->end && *json->p >= '0' && *json->p <= '9') {
            value += (*json->p++ - '0') * scale;
            scale *= 0.1;
        }
    }
    if (json->p < json->end && (*json->p == 'e' || *json->p == 'E')) {
        return false; // no exponent support
    }
    *out = negative ? -value : value;
    return true;
}

bool cyd_json_bool(cyd_json_t *json, bool *out) {
    skip_ws(json);
    if (json->end - json->p >= 4 && memcmp(json->p, "true", 4) == 0) {
        json->p += 4;
        *out = true;
        return true;
    }
    if (json->end - json->p >= 5 && memcmp(json->p, "false", 5) == 0) {
        json->p += 5;
        *out = false;
        return true;
    }
    return false;
}

bool cyd_json_ptr_span(cyd_json_t *json, const char **start, size_t *len) {
    skip_ws(json);
    const char *begin = json->p;
    if (!cyd_json_skip(json)) {
        return false;
    }
    *start = begin;
    *len = (size_t)(json->p - begin);
    return true;
}

bool cyd_json_raw(cyd_json_t *json, const char **start, size_t *len) {
    return cyd_json_ptr_span(json, start, len);
}

bool cyd_json_skip(cyd_json_t *json) {
    skip_ws(json);
    const char c = cyd_json_peek(json);
    if (c == '"') {
        return cyd_json_string(json, NULL, 0);
    }
    if (c == '{' || c == '[') {
        const char close = c == '{' ? '}' : ']';
        json->p++;
        if (cyd_json_eat(json, close)) {
            return true;
        }
        for (;;) {
            if (c == '{') {
                if (!cyd_json_string(json, NULL, 0) || !cyd_json_eat(json, ':')) {
                    return false;
                }
            }
            if (!cyd_json_skip(json)) {
                return false;
            }
            if (cyd_json_eat(json, close)) {
                return true;
            }
            if (!cyd_json_eat(json, ',')) {
                return false;
            }
        }
    }
    if (json->end - json->p >= 4 && memcmp(json->p, "true", 4) == 0) {
        json->p += 4;
        return true;
    }
    if (json->end - json->p >= 5 && memcmp(json->p, "false", 5) == 0) {
        json->p += 5;
        return true;
    }
    if (json->end - json->p >= 4 && memcmp(json->p, "null", 4) == 0) {
        json->p += 4;
        return true;
    }
    double ignored = 0;
    return cyd_json_number(json, &ignored);
}

bool cyd_json_member(cyd_json_t *json, char *name, size_t cap) {
    if (!cyd_json_string(json, name, cap)) {
        return false;
    }
    return cyd_json_eat(json, ':');
}
