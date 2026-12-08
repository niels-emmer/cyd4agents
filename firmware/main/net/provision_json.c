#include "provision_json.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "json.h"

// One raw string value, larger than every field limit so an over-long value is measured rather than
// truncated into something that looks valid. ~600 bytes, needed only while one CYDPROV document is
// parsed; allocated per call and freed before cyd_prov_parse returns.
#define PROV_SCRATCH 600

bool cyd_prov_is_hex(const char *text) {
    if (text == NULL || text[0] == '\0') {
        return false;
    }
    for (const char *p = text; *p != '\0'; p++) {
        const char c = *p;
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')) {
            continue;
        }
        return false;
    }
    return true;
}

// The one message that needs a field name. Static because it is the value cyd_prov_parse returns:
// it must stay valid after the per-call scratch heap block is freed, and the caller logs it
// immediately. 96 bytes is not worth the lifetime problem an allocated message would create.
static char s_error[96];

// Reads one string member into `scratch`. Distinguishes "this is not a string" from
// "the document is broken mid-string", which are different faults for whoever typed the line.
static const char *read_string(cyd_json_t *json, const char *name, char *scratch) {
    if (cyd_json_peek(json) != '"') {
        snprintf(s_error, sizeof(s_error), "%s must be a string", name);
        return s_error;
    }
    if (!cyd_json_string(json, scratch, PROV_SCRATCH)) {
        return "malformed JSON";
    }
    return NULL;
}

static bool copy_field(char *out, size_t cap, const char *value) {
    const size_t len = strlen(value);
    if (len + 1 > cap) {
        return false;
    }
    memcpy(out, value, len + 1);
    return true;
}

// Mirrors cyd_ha_url_problem() in net/ha.c; the messages are identical so the serial console and the
// `ha_config_set` tool answer a bad URL the same way.
static const char *validate_ha_url(const char *url) {
    if (url[0] == '\0') {
        return "url is required";
    }
    if (strlen(url) > CYD_PROV_HA_URL_MAX) {
        return "url is too long";
    }
    if (strncmp(url, "https://", 8) == 0) {
        return "https is not supported; use the LAN plain-HTTP endpoint";
    }
    if (strncmp(url, "http://", 7) != 0) {
        return "url must start with http://";
    }
    if (url[7] == '\0') {
        return "url must include a host";
    }
    for (const char *p = url; *p != '\0'; p++) {
        if ((unsigned char)*p <= 0x20) {
            return "url must not contain spaces or control characters";
        }
        if (*p == '"' || *p == '\\') {
            return "url must not contain quotes or backslashes";
        }
    }
    return NULL;
}

static const char *parse_field(cyd_json_t *json, const char *name, char *scratch,
                               cyd_prov_request_t *out) {
    if (strcmp(name, "ssid") == 0) {
        const char *string_problem = read_string(json, "ssid", scratch);
        if (string_problem != NULL) {
            return string_problem;
        }
        const size_t len = strlen(scratch);
        if (len == 0 || len > CYD_PROV_SSID_MAX) {
            return "ssid must be 1..32 characters";
        }
        memcpy(out->ssid, scratch, len + 1);
        out->has_ssid = true;
        return NULL;
    }
    if (strcmp(name, "password") == 0) {
        const char *string_problem = read_string(json, "password", scratch);
        if (string_problem != NULL) {
            return string_problem;
        }
        // An empty passphrase is legal (open network), so only the upper bound is enforced here.
        if (strlen(scratch) > CYD_PROV_PASSWORD_MAX) {
            return "password must be at most 64 characters";
        }
        if (!copy_field(out->password, sizeof(out->password), scratch)) {
            return "password must be at most 64 characters";
        }
        out->has_password = true;
        return NULL;
    }
    if (strcmp(name, "ha_url") == 0) {
        const char *string_problem = read_string(json, "ha_url", scratch);
        if (string_problem != NULL) {
            return string_problem;
        }
        const char *problem = validate_ha_url(scratch);
        if (problem != NULL) {
            return problem;
        }
        if (!copy_field(out->ha_url, sizeof(out->ha_url), scratch)) {
            return "url is too long";
        }
        out->has_ha_url = true;
        return NULL;
    }
    if (strcmp(name, "ha_token") == 0) {
        const char *string_problem = read_string(json, "ha_token", scratch);
        if (string_problem != NULL) {
            return string_problem;
        }
        const size_t len = strlen(scratch);
        if (len == 0 || len > CYD_PROV_HA_TOKEN_MAX) {
            return "ha_token must be 1..512 characters";
        }
        memcpy(out->ha_token, scratch, len + 1);
        out->has_ha_token = true;
        return NULL;
    }
    if (strcmp(name, "device_token") == 0) {
        const char *string_problem = read_string(json, "device_token", scratch);
        if (string_problem != NULL) {
            return string_problem;
        }
        const size_t len = strlen(scratch);
        if (len < CYD_PROV_DEVICE_TOKEN_MIN || len > CYD_PROV_DEVICE_TOKEN_MAX || !cyd_prov_is_hex(scratch)) {
            return "device_token must be 16..64 hex characters";
        }
        memcpy(out->device_token, scratch, len + 1);
        out->has_device_token = true;
        return NULL;
    }
    // Forward compatibility: a member this firmware does not know is skipped, not fatal. It is never
    // stored, so a future field cannot smuggle anything past this build's limits.
    return cyd_json_skip(json) ? NULL : "malformed JSON";
}

static const char *parse_document(const char *text, size_t len, cyd_prov_request_t *out,
                                  char *scratch) {
    cyd_json_t json;
    cyd_json_init(&json, text, len);
    if (!cyd_json_eat(&json, '{')) {
        return "request must be a JSON object";
    }
    if (!cyd_json_eat(&json, '}')) {
        for (;;) {
            char name[24];
            if (!cyd_json_member(&json, name, sizeof(name))) {
                return "malformed JSON";
            }
            const char *problem = parse_field(&json, name, scratch, out);
            if (problem != NULL) {
                return problem;
            }
            if (cyd_json_eat(&json, '}')) {
                break;
            }
            if (!cyd_json_eat(&json, ',')) {
                return "malformed JSON";
            }
        }
    }
    if (cyd_json_peek(&json) != '\0') {
        return "unexpected data after the JSON object";
    }

    if (!out->has_ssid && !out->has_password && !out->has_ha_url && !out->has_ha_token &&
        !out->has_device_token) {
        return "at least one of ssid, password, ha_url, ha_token, device_token is required";
    }
    // WiFi credentials are only meaningful as a pair, and half of one would otherwise be a silent
    // no-op on a device that still joins the old network.
    if (out->has_ssid != out->has_password) {
        return "ssid and password must be provided together";
    }
    return NULL;
}

const char *cyd_prov_parse(const char *text, size_t len, cyd_prov_request_t *out) {
    if (out == NULL) {
        return "no destination";
    }
    memset(out, 0, sizeof(*out));
    if (text == NULL || len == 0) {
        return "request is empty";
    }
    if (len > CYD_PROV_JSON_MAX) {
        return "request is too long";
    }

    // The raw-value scratch is needed only for this document. On allocation failure the line is
    // rejected whole (the caller logs the message and drops it), never half-applied.
    char *scratch = malloc(PROV_SCRATCH);
    if (scratch == NULL) {
        return "insufficient memory";
    }
    const char *problem = parse_document(text, len, out, scratch);
    free(scratch);
    return problem;
}
