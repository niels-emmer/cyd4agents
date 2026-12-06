// ha.c's pure parts: request-component charset validation (F1) and Home Assistant state/attribute
// parsing and formatting (F10). No network: HTTP, NVS and UI are host stubs.
#include <string.h>

#include "ha.h"
#include "test.h"

static void check_request_charset(void) {
    // domain/service: [a-z0-9_]+
    CHECK(cyd_ha_valid_name("light"));
    CHECK(cyd_ha_valid_name("set_temperature"));
    CHECK(cyd_ha_valid_name("input_boolean"));
    CHECK(cyd_ha_valid_name("a1_"));
    CHECK(!cyd_ha_valid_name(""));
    CHECK(!cyd_ha_valid_name(NULL));
    CHECK(!cyd_ha_valid_name("Light"));
    CHECK(!cyd_ha_valid_name("light-1"));
    CHECK(!cyd_ha_valid_name("light.kitchen"));  // a dot is not a domain/service char
    CHECK(!cyd_ha_valid_name("light/x"));
    CHECK(!cyd_ha_valid_name("light service"));
    CHECK(!cyd_ha_valid_name("light?"));

    // entity_id: [a-z0-9_.]+
    CHECK(cyd_ha_valid_entity("light.kitchen"));
    CHECK(cyd_ha_valid_entity("sensor.living_temperature"));
    CHECK(cyd_ha_valid_entity("a.b.c"));
    CHECK(cyd_ha_valid_entity("input_boolean.vacation"));
    CHECK(!cyd_ha_valid_entity(""));
    CHECK(!cyd_ha_valid_entity(NULL));
    CHECK(!cyd_ha_valid_entity("Light.kitchen"));
    CHECK(!cyd_ha_valid_entity("light-kitchen"));
    CHECK(!cyd_ha_valid_entity("light/kitchen"));
    CHECK(!cyd_ha_valid_entity("light kitchen"));
    CHECK(!cyd_ha_valid_entity("light?x=1"));
}

static void check_parse(void) {
    // A light: state plus the fixed attribute subset; unknown and nested attributes are skipped.
    static const char *LIGHT =
        "{\"entity_id\":\"light.kitchen\",\"state\":\"on\",\"attributes\":{"
        "\"friendly_name\":\"Kitchen \\\"Main\\\" Light\","
        "\"unit_of_measurement\":\"%\",\"brightness\":128,"
        "\"supported_features\":41,\"icon\":\"mdi:light\",\"nested\":{\"a\":1}},"
        "\"last_changed\":\"2026-01-01T00:00:00\"}";
    char state[48] = "";
    cyd_ha_attrs_t attrs;
    CHECK(cyd_ha_parse_state(LIGHT, strlen(LIGHT), state, sizeof(state), &attrs));
    CHECK_STR(state, "on");
    CHECK(attrs.has_friendly_name);
    CHECK_STR(attrs.friendly_name, "Kitchen \"Main\" Light");
    CHECK(attrs.has_unit);
    CHECK_STR(attrs.unit, "%");
    CHECK(attrs.has_brightness);
    CHECK_EQ_INT(attrs.brightness, 128);
    CHECK(!attrs.has_current_temperature);
    CHECK(!attrs.has_temperature);

    // A climate entity: the numeric attributes parse too.
    static const char *CLIMATE =
        "{\"state\":\"heat\",\"attributes\":{\"current_temperature\":21.5,"
        "\"temperature\":22.0,\"friendly_name\":\"Living\"}}";
    char climate_state[48] = "";
    cyd_ha_attrs_t climate_attrs;
    CHECK(cyd_ha_parse_state(CLIMATE, strlen(CLIMATE), climate_state, sizeof(climate_state),
                             &climate_attrs));
    CHECK_STR(climate_state, "heat");
    CHECK(climate_attrs.has_current_temperature);
    CHECK(climate_attrs.current_temperature > 21.49 && climate_attrs.current_temperature < 21.51);
    CHECK(climate_attrs.has_temperature);
    CHECK(climate_attrs.temperature > 21.99 && climate_attrs.temperature < 22.01);

    // No attributes member: state parses and the attribute flags stay clear.
    static const char *PLAIN = "{\"entity_id\":\"sensor.x\",\"state\":\"idle\"}";
    char plain_state[48] = "";
    cyd_ha_attrs_t plain_attrs;
    memset(&plain_attrs, 0xa5, sizeof(plain_attrs));
    CHECK(cyd_ha_parse_state(PLAIN, strlen(PLAIN), plain_state, sizeof(plain_state), &plain_attrs));
    CHECK_STR(plain_state, "idle");
    CHECK(!plain_attrs.has_friendly_name);
    CHECK(!plain_attrs.has_unit);
    CHECK(!plain_attrs.has_brightness);

    // A state longer than the caller's buffer is truncated but still consumed.
    static const char *LONG_STATE = "{\"state\":\"running\"}";
    char small[4];
    CHECK(cyd_ha_parse_state(LONG_STATE, strlen(LONG_STATE), small, sizeof(small), NULL));
    CHECK_STR(small, "run");

    // Malformed or state-less documents are rejected.
    CHECK(!cyd_ha_parse_state("", 0, state, sizeof(state), NULL));
    CHECK(!cyd_ha_parse_state("{\"attributes\":{}}", 16, state, sizeof(state), NULL));
    CHECK(!cyd_ha_parse_state("{\"state\":", 9, state, sizeof(state), NULL));
    CHECK(!cyd_ha_parse_state("not json", 8, state, sizeof(state), NULL));
}

static void check_format(void) {
    cyd_ha_attrs_t attrs;
    memset(&attrs, 0, sizeof(attrs));
    attrs.has_friendly_name = true;
    strcpy(attrs.friendly_name, "Kitchen \"Main\"");
    attrs.has_unit = true;
    strcpy(attrs.unit, "%");
    attrs.has_current_temperature = true;
    attrs.current_temperature = 21.5;
    attrs.has_brightness = true;
    attrs.brightness = 128;
    attrs.has_temperature = true;
    attrs.temperature = -3.25;

    char out[320];
    const int n = cyd_ha_format_state_entry("light.kitchen", "on", &attrs, out, sizeof(out));
    CHECK(n > 0);
    CHECK_EQ_INT(n, (int)strlen(out));
    CHECK_CONTAINS(out, "\"entity\":\"light.kitchen\"");
    CHECK_CONTAINS(out, "\"state\":\"on\"");
    CHECK_CONTAINS(out, "\"attrs\":{");
    CHECK_CONTAINS(out, "\"friendly_name\":\"Kitchen \\\"Main\\\"\"");
    CHECK_CONTAINS(out, "\"unit_of_measurement\":\"%\"");
    CHECK_CONTAINS(out, "\"current_temperature\":21.50");
    CHECK_CONTAINS(out, "\"brightness\":128");
    CHECK_CONTAINS(out, "\"temperature\":-3.25");

    // A state with quotes is escaped, and no attribute keys appear when there are no attributes.
    char escaped[160];
    const int e = cyd_ha_format_state_entry("sensor.x", "he said \"hi\"", NULL, escaped,
                                            sizeof(escaped));
    CHECK(e > 0);
    CHECK_STR(escaped, "{\"entity\":\"sensor.x\",\"state\":\"he said \\\"hi\\\"\",\"attrs\":{}}");
    CHECK_NOT_CONTAINS(escaped, "friendly_name");

    // A buffer too small for the object is refused rather than truncated.
    char tiny[8];
    CHECK_EQ_INT(cyd_ha_format_state_entry("light.kitchen", "on", NULL, tiny, sizeof(tiny)), -1);
}

static void check_config(void) {
    // URL must be plain HTTP and include a host.
    CHECK(cyd_ha_url_problem("http://192.168.101.10:8123") == NULL);
    CHECK(cyd_ha_url_problem("http://homeassistant.local:8123") == NULL);
    CHECK(cyd_ha_url_problem("http://ha:8123/") == NULL);
    CHECK(cyd_ha_url_problem(NULL) != NULL);
    CHECK(cyd_ha_url_problem("") != NULL);
    CHECK(cyd_ha_url_problem("http://") != NULL);
    CHECK(cyd_ha_url_problem("ftp://ha:8123") != NULL);
    CHECK(cyd_ha_url_problem("HTTP://ha:8123") != NULL);
    CHECK(cyd_ha_url_problem("http://ha 8123") != NULL);
    const char *https_problem = cyd_ha_url_problem("https://ha:8123");
    CHECK(https_problem != NULL);
    CHECK(https_problem != NULL && strstr(https_problem, "plain-HTTP") != NULL);

    // Token: non-empty and within the NVS field size.
    CHECK(cyd_ha_token_problem("abc123") == NULL);
    CHECK(cyd_ha_token_problem(NULL) != NULL);
    CHECK(cyd_ha_token_problem("") != NULL);
    char long_token[300];
    memset(long_token, 'a', sizeof(long_token) - 1);
    long_token[sizeof(long_token) - 1] = '\0';
    CHECK(cyd_ha_token_problem(long_token) != NULL);

    char long_url[120];
    memset(long_url, 'a', sizeof(long_url) - 1);
    long_url[sizeof(long_url) - 1] = '\0';
    CHECK(cyd_ha_url_problem(long_url) != NULL);

    // The read side never exposes a token, only whether one is set.
    cyd_ha_config_t current = cyd_ha_config_get();
    CHECK(!current.configured);
    CHECK(!current.has_token);
    CHECK_STR(current.url, "");

    // An https:// config is refused before any NVS write, with the plain-HTTP message.
    cyd_ha_config_result_t result = cyd_ha_config_set("https://ha:8123", "token");
    CHECK(!result.ok);
    CHECK_CONTAINS(result.error, "plain-HTTP");
    CHECK(!result.has_token);

    // An empty token is refused too.
    result = cyd_ha_config_set("http://ha:8123", "");
    CHECK(!result.ok);
    CHECK_CONTAINS(result.error, "token");

    // A valid URL passes validation and reaches the store (which fails in the host stub).
    result = cyd_ha_config_set("http://ha:8123", NULL);
    CHECK(!result.ok);
    CHECK_CONTAINS(result.error, "store");

    // With neither field there is nothing to change: the effective config is returned.
    result = cyd_ha_config_set(NULL, NULL);
    CHECK(result.ok);
    CHECK_STR(result.url, "");
    CHECK(!result.has_token);
}

int main(void) {
    check_request_charset();
    check_parse();
    check_format();
    check_config();
    TEST_SUMMARY();
}
