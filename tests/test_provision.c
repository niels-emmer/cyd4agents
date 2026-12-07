// provision_json.c: the `CYDPROV <json>` line a browser setup form sends. This is the only path that
// stores a WiFi passphrase and two tokens at once, so the boundary cases (spaces, a 200+ character
// HA JWT, an oversize document, an https URL, a non-hex device token) are the point of the test.
#include <string.h>

#include "provision_json.h"
#include "test.h"

static cyd_prov_request_t request;

// Parses with the real length; returns the parser's verdict.
static const char *parse(const char *text) {
    return cyd_prov_parse(text, strlen(text), &request);
}

static void build(char *out, size_t cap, const char *prefix, size_t ones, const char *suffix) {
    size_t used = 0;
    used += (size_t)snprintf(out + used, cap - used, "%s", prefix);
    for (size_t i = 0; i < ones && used + 1 < cap; i++) {
        out[used++] = 'a';
    }
    out[used] = '\0';
    if (suffix != NULL) {
        snprintf(out + used, cap - used, "%s", suffix);
    }
}

int main(void) {
    // The whole reason for JSON: spaces inside the SSID and the passphrase.
    {
        const char *problem = parse("{\"ssid\":\"My Home Net\",\"password\":\"pa ss word \"}");
        CHECK(problem == NULL);
        CHECK(request.has_ssid && request.has_password);
        CHECK_STR(request.ssid, "My Home Net");
        CHECK_STR(request.password, "pa ss word ");
        CHECK(!request.has_ha_url && !request.has_ha_token && !request.has_device_token);
    }

    // Escapes are decoded by the JSON cursor, not stored raw.
    {
        CHECK(parse("{\"ssid\":\"a\\\"b\",\"password\":\"p\\\\w\"}") == NULL);
        CHECK_STR(request.ssid, "a\"b");
        CHECK_STR(request.password, "p\\w");
    }

    // A 32-character SSID is legal; 33 is not.
    {
        char doc[128];
        build(doc, sizeof(doc), "{\"ssid\":\"", 32, "\",\"password\":\"x\"}");
        CHECK(parse(doc) == NULL);
        CHECK_EQ_INT(strlen(request.ssid), 32);
        build(doc, sizeof(doc), "{\"ssid\":\"", 33, "\",\"password\":\"x\"}");
        CHECK(parse(doc) != NULL);
    }

    // A 64-character passphrase is legal; 65 is not.
    {
        char doc[192];
        build(doc, sizeof(doc), "{\"ssid\":\"net\",\"password\":\"", 64, "\"}");
        CHECK(parse(doc) == NULL);
        CHECK_EQ_INT(strlen(request.password), 64);
        build(doc, sizeof(doc), "{\"ssid\":\"net\",\"password\":\"", 65, "\"}");
        CHECK_STR(parse(doc), "password must be at most 64 characters");
    }

    // A realistic HA long-lived JWT (~200 chars) and the full 512-character ceiling.
    {
        static const char JWT_HEAD[] = "eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.";
        char doc[800];
        char prefix[64];
        snprintf(prefix, sizeof(prefix), "{\"ha_token\":\"%s", JWT_HEAD);
        build(doc, sizeof(doc), prefix, 180, "\"}");
        CHECK(parse(doc) == NULL);
        CHECK_EQ_INT(strlen(request.ha_token), strlen(JWT_HEAD) + 180);
        build(doc, sizeof(doc), "{\"ha_token\":\"", 512, "\"}");
        CHECK(parse(doc) == NULL);
        CHECK_EQ_INT(strlen(request.ha_token), 512);
        // One byte over the advertised ceiling is refused, and not silently shortened.
        build(doc, sizeof(doc), "{\"ha_token\":\"", 513, "\"}");
        CHECK_STR(parse(doc), "ha_token must be 1..512 characters");
        CHECK(!request.has_ha_token);
        CHECK_STR(parse("{\"ha_token\":\"\"}"), "ha_token must be 1..512 characters");
    }

    // https is refused with the existing message; a non-http scheme and a hostless URL too.
    {
        CHECK_STR(parse("{\"ha_url\":\"https://ha.local:8123\",\"ha_token\":\"t\"}"),
                  "https is not supported; use the LAN plain-HTTP endpoint");
        CHECK_STR(parse("{\"ha_url\":\"ftp://ha.local\"}"), "url must start with http://");
        CHECK_STR(parse("{\"ha_url\":\"http://\"}"), "url must include a host");
        CHECK_STR(parse("{\"ha_url\":\"http://ha local:8123\"}"),
                  "url must not contain spaces or control characters");
    }

    // A plain LAN http:// URL of the advertised 96 characters is accepted, 97 is not.
    {
        char doc[192];
        // "http://" (7) + 88 host characters + ":8123" (5) = 100; build an exactly-96 URL instead.
        char url[104];
        snprintf(url, sizeof(url), "http://");
        for (size_t i = 7; i < 96; i++) {
            url[i] = 'h';
        }
        url[96] = '\0';
        snprintf(doc, sizeof(doc), "{\"ha_url\":\"%s\",\"ha_token\":\"t\"}", url);
        CHECK(parse(doc) == NULL);
        CHECK_EQ_INT(strlen(request.ha_url), 96);
        snprintf(doc, sizeof(doc), "{\"ha_url\":\"%sx\",\"ha_token\":\"t\"}", url);
        CHECK_STR(parse(doc), "url is too long");
    }

    // Device token: 16..64 hex only.
    {
        CHECK(parse("{\"device_token\":\"0123456789abcdef\"}") == NULL);
        CHECK_STR(request.device_token, "0123456789abcdef");
        CHECK_STR(parse("{\"device_token\":\"0123456789abcde\"}"),
                  "device_token must be 16..64 hex characters");
        CHECK_STR(parse("{\"device_token\":\"0123456789abcdezzz\"}"),
                  "device_token must be 16..64 hex characters");
        CHECK_STR(parse("{\"device_token\":\"\"}"), "device_token must be 16..64 hex characters");
        char doc[160];
        build(doc, sizeof(doc), "{\"device_token\":\"", 64, "\"}");
        CHECK(parse(doc) == NULL);
        build(doc, sizeof(doc), "{\"device_token\":\"", 65, "\"}");
        CHECK(parse(doc) != NULL);
        CHECK(cyd_prov_is_hex("deadBEEF0123"));
        CHECK(!cyd_prov_is_hex("dead beef 0123"));
        CHECK(!cyd_prov_is_hex(""));
    }

    // Missing everything, and a half WiFi pair, are refused.
    {
        CHECK_STR(parse("{}"),
                  "at least one of ssid, password, ha_url, ha_token, device_token is required");
        CHECK_STR(parse("{\"ssid\":\"net\"}"), "ssid and password must be provided together");
        CHECK_STR(parse("{\"password\":\"x\"}"), "ssid and password must be provided together");
        // An open network: an empty passphrase is allowed as long as the SSID is there.
        CHECK(parse("{\"ssid\":\"open-net\",\"password\":\"\"}") == NULL);
        CHECK(request.has_password && request.password[0] == '\0');
    }

    // Only the HA half, and only the token half, are each valid on their own.
    {
        CHECK(parse("{\"ha_url\":\"http://ha.local:8123\"}") == NULL);
        CHECK(request.has_ha_url && !request.has_ha_token);
        CHECK(parse("{\"ha_token\":\"t\"}") == NULL);
        CHECK(!request.has_ha_url && request.has_ha_token);
        CHECK(parse("{\"device_token\":\"0123456789abcdef\"}") == NULL);
        CHECK(!request.has_ssid && !request.has_ha_token);
    }

    // Unknown members are skipped (forward compatibility) and never stored.
    {
        CHECK(parse("{\"future\":\"value\",\"ssid\":\"net\",\"password\":\"pw\","
                    "\"nested\":{\"a\":[1,2,3]},\"flag\":true}") == NULL);
        CHECK_STR(request.ssid, "net");
        CHECK_STR(request.password, "pw");
    }

    // Malformed documents are refused, and a partial one never stores half a value.
    {
        CHECK_STR(parse(""), "request is empty");
        CHECK_STR(parse("[]"), "request must be a JSON object");
        CHECK_STR(parse("{\"ssid\":\"net\",\"password\":\"pw\""), "malformed JSON");
        CHECK_STR(parse("{\"ssid\":\"net\" \"password\":\"pw\"}"), "malformed JSON");
        CHECK_STR(parse("{\"ssid\":\"net\",\"password\":\"pw\"} trailing"),
                  "unexpected data after the JSON object");
        CHECK_STR(parse("{\"ssid\":123}"), "ssid must be a string");
        CHECK_STR(parse("{\"ha_token\":true}"), "ha_token must be a string");
        // A broken string must not leave a truncated SSID behind in the output struct.
        CHECK(parse("{\"ssid\":\"net\",\"password\":\"pw\"}") == NULL);
        CHECK_STR(parse("{\"ssid\":\"partial"), "malformed JSON");
        CHECK(!request.has_ssid);
        CHECK_STR(request.ssid, "");
    }

    // Oversize: beyond the 1024-byte serial line buffer the document is refused whole.
    {
        static char doc[CYD_PROV_JSON_MAX + 64];
        build(doc, sizeof(doc), "{\"ha_token\":\"", CYD_PROV_JSON_MAX, "\"}");
        CHECK(strlen(doc) > CYD_PROV_JSON_MAX);
        CHECK_STR(parse(doc), "request is too long");
        // A long-but-legal document is still parsed, and the full 512-character token survives.
        static char ok[CYD_PROV_JSON_MAX + 1];
        build(ok, sizeof(ok), "{\"ha_token\":\"", 512, "\",\"device_token\":\"0123456789abcdef\"}");
        CHECK(parse(ok) == NULL);
        CHECK_EQ_INT(strlen(request.ha_token), 512);
        CHECK(request.has_device_token);
    }

    // A NULL destination is refused rather than dereferenced.
    CHECK_STR(cyd_prov_parse("{\"ha_token\":\"t\"}", 17, NULL), "no destination");

    TEST_SUMMARY();
}
