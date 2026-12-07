// The `CYDPROV <json>` serial line: one bounded JSON object carrying any subset of the WiFi, Home
// Assistant and device-token settings a browser setup form collects. Parsing and validation live
// here, away from NVS and ESP-IDF, so the rules are host-tested (tests/test_provision.c).
//
// JSON rather than the space-separated legacy form because an SSID or WPA passphrase may contain
// spaces, and a 200+ character HA JWT plus URL plus SSID does not fit a 256-byte line.
#pragma once

#include <stdbool.h>
#include <stddef.h>

// Field limits. One contract shared by the browser form, the firmware and the tests.
#define CYD_PROV_SSID_MAX 32
#define CYD_PROV_PASSWORD_MAX 64
#define CYD_PROV_HA_URL_MAX 96
#define CYD_PROV_HA_TOKEN_MAX 512
#define CYD_PROV_DEVICE_TOKEN_MIN 16
#define CYD_PROV_DEVICE_TOKEN_MAX 64

// The serial line buffer is 1024 bytes and the prefix "CYDPROV " takes 8, so a request document can
// never legitimately be larger than this. A longer one is refused instead of being cut short.
#define CYD_PROV_JSON_MAX 1015

typedef struct {
    bool has_ssid;
    bool has_password;
    bool has_ha_url;
    bool has_ha_token;
    bool has_device_token;
    char ssid[CYD_PROV_SSID_MAX + 1];
    char password[CYD_PROV_PASSWORD_MAX + 1];
    char ha_url[CYD_PROV_HA_URL_MAX + 1];
    char ha_token[CYD_PROV_HA_TOKEN_MAX + 1];
    char device_token[CYD_PROV_DEVICE_TOKEN_MAX + 1];
} cyd_prov_request_t;

// Parses and validates one request document. Returns NULL when `out` is usable, otherwise a short,
// client-safe reason that never contains a value from the request. Unknown members are ignored so
// the browser form can grow without breaking older firmware. Duplicate members: last one wins.
const char *cyd_prov_parse(const char *text, size_t len, cyd_prov_request_t *out);

// True when every character of a non-empty string is an ASCII hex digit.
bool cyd_prov_is_hex(const char *text);
