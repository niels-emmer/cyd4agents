// ha.c's pure parts: request-component charset validation (F1) and Home Assistant state/attribute
// parsing and formatting (F10). No network: HTTP, NVS and UI are host stubs.
#include <string.h>

#include "ha.h"
#include "model.h"
#include "test.h"

// Programmable esp_http_client double (tests/stubs/stubs.c). Records what ha.c built and returns a
// canned perform result, status code and response body.
extern void stub_http_reset(void);
extern void stub_http_set_response(const char *body, int status, esp_err_t perform_result);
extern void stub_http_fail_init(void);
extern const char *stub_http_url(void);
extern const char *stub_http_auth(void);
extern const char *stub_http_post(void);
extern int stub_http_call_count(void);
extern const char *stub_ui_last_toast(void);
extern void stub_ui_reset_toast(void);
// Host-only fault-injection hooks defined in ha.c under CYD_HA_HOST_TEST.
extern void cyd_ha_test_fail_states_snapshot(bool fail);
extern void cyd_ha_test_fail_template_alloc(bool fail);

static void set_screen(const char *doc);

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

    // An off light reports our numeric attributes as JSON null (brightness/color_mode/...). That
    // must be treated as absent, not as a parse failure (F14 follow-up found on the real light).
    static const char *LIGHT_OFF =
        "{\"entity_id\":\"light.desk_light\",\"state\":\"off\",\"attributes\":{"
        "\"brightness\":null,\"color_mode\":null,\"hs_color\":null,\"rgb_color\":null,"
        "\"friendly_name\":\"Desk light\"}}";
    char off_state[48] = "";
    cyd_ha_attrs_t off_attrs;
    CHECK(cyd_ha_parse_state(LIGHT_OFF, strlen(LIGHT_OFF), off_state, sizeof(off_state),
                             &off_attrs));
    CHECK_STR(off_state, "off");
    CHECK(!off_attrs.has_brightness);
    CHECK(off_attrs.has_friendly_name);
    CHECK_STR(off_attrs.friendly_name, "Desk light");

    // Null numerics and a null unit are skipped too; the state still parses.
    static const char *NULL_FIELDS =
        "{\"state\":\"idle\",\"attributes\":{\"current_temperature\":null,"
        "\"temperature\":null,\"unit_of_measurement\":null}}";
    char null_state[48] = "";
    cyd_ha_attrs_t null_attrs;
    CHECK(cyd_ha_parse_state(NULL_FIELDS, strlen(NULL_FIELDS), null_state, sizeof(null_state),
                             &null_attrs));
    CHECK_STR(null_state, "idle");
    CHECK(!null_attrs.has_current_temperature);
    CHECK(!null_attrs.has_temperature);
    CHECK(!null_attrs.has_unit);

    // A WLED light's attributes (effect list) can overflow the 2 KB capture. `state` precedes them,
    // so a body cut off mid-attributes still yields the state an entity/status row needs.
    static const char *TRUNCATED =
        "{\"entity_id\":\"light.wled\",\"state\":\"on\",\"attributes\":{"
        "\"effect_list\":[\"Solid\",\"Blink\",\"Breathe\",\"Wipe\",\"Fade\"";
    char trunc_state[48] = "";
    cyd_ha_attrs_t trunc_attrs;
    CHECK(cyd_ha_parse_state(TRUNCATED, strlen(TRUNCATED), trunc_state, sizeof(trunc_state),
                             &trunc_attrs));
    CHECK_STR(trunc_state, "on");
    // Without an attributes request the same truncated body also keeps the state.
    char bare_state[48] = "";
    CHECK(cyd_ha_parse_state(TRUNCATED, strlen(TRUNCATED), bare_state, sizeof(bare_state), NULL));
    CHECK_STR(bare_state, "on");
    // A body with no state at all is still a parse failure.
    static const char *NO_STATE = "{\"entity_id\":\"light.wled\",\"attributes\":{";
    CHECK(!cyd_ha_parse_state(NO_STATE, strlen(NO_STATE), trunc_state, sizeof(trunc_state), NULL));

    // A climate entity: the numeric attributes parse too, including its range.
    static const char *CLIMATE =
        "{\"state\":\"heat\",\"attributes\":{\"current_temperature\":21.5,"
        "\"temperature\":22.0,\"min_temp\":16,\"max_temp\":28,\"target_temp_step\":0.5,"
        "\"unit_of_measurement\":\"C\",\"friendly_name\":\"Living\"}}";
    char climate_state[48] = "";
    cyd_ha_attrs_t climate_attrs;
    CHECK(cyd_ha_parse_state(CLIMATE, strlen(CLIMATE), climate_state, sizeof(climate_state),
                             &climate_attrs));
    CHECK_STR(climate_state, "heat");
    CHECK(climate_attrs.has_current_temperature);
    CHECK(climate_attrs.current_temperature > 21.49 && climate_attrs.current_temperature < 21.51);
    CHECK(climate_attrs.has_temperature);
    CHECK(climate_attrs.temperature > 21.99 && climate_attrs.temperature < 22.01);
    CHECK(climate_attrs.has_min_temp && climate_attrs.min_temp > 15.99 && climate_attrs.min_temp < 16.01);
    CHECK(climate_attrs.has_max_temp && climate_attrs.max_temp > 27.99 && climate_attrs.max_temp < 28.01);
    CHECK(climate_attrs.has_target_temp_step);
    CHECK(climate_attrs.target_temp_step > 0.49 && climate_attrs.target_temp_step < 0.51);
    CHECK_STR(climate_attrs.unit, "C");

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
    attrs.has_min_temp = true;
    attrs.min_temp = 5;
    attrs.has_max_temp = true;
    attrs.max_temp = 30;
    attrs.has_target_temp_step = true;
    attrs.target_temp_step = 0.5;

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
    CHECK_CONTAINS(out, "\"min_temp\":5.00");
    CHECK_CONTAINS(out, "\"max_temp\":30.00");
    CHECK_CONTAINS(out, "\"target_temp_step\":0.50");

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

    // L7: a max-length friendly name (quotes force escaping) plus a max-length unit plus the full
    // climate set must keep EVERY attribute. The entry is formatted directly into `out`, so there is
    // no fixed attribute budget that could silently drop min_temp/max_temp/target_temp_step.
    cyd_ha_attrs_t wide;
    memset(&wide, 0, sizeof(wide));
    wide.has_friendly_name = true;
    static char wide_name[48];
    memset(wide_name, 'N', 47);
    wide_name[0] = '"';
    wide_name[46] = '"';
    wide_name[47] = '\0';
    strcpy(wide.friendly_name, wide_name);
    wide.has_unit = true;
    strcpy(wide.unit, "%CelsiusUnit15!");  // 15 chars, the longest unit the parser keeps
    wide.has_current_temperature = true;
    wide.current_temperature = 21.5;
    wide.has_brightness = true;
    wide.brightness = 200;
    wide.has_temperature = true;
    wide.temperature = 22.0;
    wide.has_min_temp = true;
    wide.min_temp = 16;
    wide.has_max_temp = true;
    wide.max_temp = 28;
    wide.has_target_temp_step = true;
    wide.target_temp_step = 0.5;

    char wide_out[512];
    memset(wide_out, 0, sizeof(wide_out));
    const int w = cyd_ha_format_state_entry("climate.living_room", "heat", &wide, wide_out,
                                            sizeof(wide_out));
    CHECK(w > 0);
    CHECK_EQ_INT(w, (int)strlen(wide_out));
    CHECK_CONTAINS(wide_out, "\"friendly_name\":\"\\\"NNN");  // name survived and is escaped
    CHECK_CONTAINS(wide_out, "\"unit_of_measurement\":\"%CelsiusUnit15!\"");
    CHECK_CONTAINS(wide_out, "\"current_temperature\":21.50");
    CHECK_CONTAINS(wide_out, "\"brightness\":200");
    CHECK_CONTAINS(wide_out, "\"temperature\":22.00");
    CHECK_CONTAINS(wide_out, "\"min_temp\":16.00");
    CHECK_CONTAINS(wide_out, "\"max_temp\":28.00");
    CHECK_CONTAINS(wide_out, "\"target_temp_step\":0.50");
    // Eight attributes are present, none dropped.
    int attr_keys = 0;
    static const char *const KEYS[] = {"friendly_name", "unit_of_measurement", "current_temperature",
                                       "brightness",    "temperature",          "min_temp",
                                       "max_temp",      "target_temp_step"};
    for (size_t i = 0; i < sizeof(KEYS) / sizeof(KEYS[0]); i++) {
        if (strstr(wide_out, KEYS[i]) != NULL) attr_keys++;
    }
    CHECK_EQ_INT(attr_keys, 8);
    // When the whole entry cannot fit, it is refused whole rather than emitted with missing attrs.
    char narrow[120];
    CHECK_EQ_INT(cyd_ha_format_state_entry("climate.living_room", "heat", &wide, narrow,
                                          sizeof(narrow)), -1);
}

static void check_config(void) {
    // URL must be plain HTTP and include a host.
    CHECK(cyd_ha_url_problem("http://192.168.1.10:8123") == NULL);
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

    // Token: non-empty and within the NVS field size (a 512-character ceiling, so a ~200-character
    // HA long-lived JWT fits with room to spare).
    CHECK(cyd_ha_token_problem("abc123") == NULL);
    CHECK(cyd_ha_token_problem(NULL) != NULL);
    CHECK(cyd_ha_token_problem("") != NULL);
    static char long_token[600];
    memset(long_token, 'a', 512);
    long_token[512] = '\0';
    CHECK(cyd_ha_token_problem(long_token) == NULL);
    memset(long_token, 'a', 513);
    long_token[513] = '\0';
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

// Drives the real request path (URL/header building, response handling, every failure branch) over
// the programmable HTTP double. Regression guard for the F14 stack crash: no input may crash, and
// every bad outcome must be a structured error.
static void check_http(void) {
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");

    // Success: URL and Authorization are built from base+path+token, and the body parses.
    stub_http_reset();
    stub_http_set_response(
        "{\"entity_id\":\"sensor.niels_phone_battery_level\",\"state\":\"74\","
        "\"attributes\":{\"friendly_name\":\"Phone\",\"unit_of_measurement\":\"%\","
        "\"brightness\":128,\"temperature\":21.5}}",
        200, ESP_OK);
    char state[48] = "";
    cyd_ha_attrs_t attrs;
    CHECK_EQ_INT(cyd_ha_get_state_full("sensor.niels_phone_battery_level", state, sizeof(state),
                                       &attrs),
                 ESP_OK);
    CHECK_STR(state, "74");
    CHECK(attrs.has_friendly_name);
    CHECK_STR(attrs.friendly_name, "Phone");
    CHECK_STR(attrs.unit, "%");
    CHECK_EQ_INT(attrs.brightness, 128);
    CHECK_STR(stub_http_url(),
              "http://192.168.1.10:8123/api/states/sensor.niels_phone_battery_level");
    CHECK_STR(stub_http_auth(), "Bearer tok");

    char json[512];
    CHECK_EQ_INT(
        cyd_ha_states_json("sensor.niels_phone_battery_level", NULL, json, sizeof(json)), 1);
    CHECK_CONTAINS(json, "\"state\":\"74\"");

    // A 2xx off-light body with null attributes over the full path is a value, not a 503.
    stub_http_reset();
    stub_http_set_response(
        "{\"state\":\"off\",\"attributes\":{\"brightness\":null,\"friendly_name\":\"Desk light\"}}",
        200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_get_state_full("light.desk_light", state, sizeof(state), &attrs), ESP_OK);
    CHECK_STR(state, "off");
    CHECK(!attrs.has_brightness);
    CHECK_STR(attrs.friendly_name, "Desk light");

    // Connection refused, timeout and allocation failure return the error; they do not crash.
    stub_http_reset();
    stub_http_set_response("", 0, ESP_FAIL);
    CHECK_EQ_INT(cyd_ha_get_state_full("sensor.x", state, sizeof(state), NULL), ESP_FAIL);
    stub_http_set_response("", 0, ESP_ERR_TIMEOUT);
    CHECK_EQ_INT(cyd_ha_get_state_full("sensor.x", state, sizeof(state), NULL), ESP_ERR_TIMEOUT);
    stub_http_fail_init();
    CHECK_EQ_INT(cyd_ha_get_state_full("sensor.x", state, sizeof(state), NULL), ESP_ERR_NO_MEM);

    // Non-2xx, empty body, malformed JSON and a missing state are all a structured invalid response.
    stub_http_reset();
    stub_http_set_response("{\"state\":\"on\"}", 500, ESP_OK);
    CHECK_EQ_INT(cyd_ha_get_state_full("sensor.x", state, sizeof(state), NULL),
                 ESP_ERR_INVALID_RESPONSE);
    stub_http_set_response("", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_get_state_full("sensor.x", state, sizeof(state), NULL),
                 ESP_ERR_INVALID_RESPONSE);
    stub_http_set_response("not json", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_get_state_full("sensor.x", state, sizeof(state), NULL),
                 ESP_ERR_INVALID_RESPONSE);
    stub_http_set_response("{\"attributes\":{}}", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_get_state_full("sensor.x", state, sizeof(state), NULL),
                 ESP_ERR_INVALID_RESPONSE);

    // A failed direct read is reported as -1 so api.c can answer 503 instead of an empty array.
    stub_http_reset();
    stub_http_set_response("", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_states_json("sensor.x", NULL, json, sizeof(json)), -1);

    // M8: a failed bound-screen snapshot allocation is a DISTINCT OOM code (-2), never a valid empty
    // array; the explicit-entity path keeps its -1 semantics even while the snapshot fault is armed.
    cyd_model_init();
    stub_http_reset();
    stub_http_set_response("", 200, ESP_OK);
    cyd_ha_test_fail_states_snapshot(true);
    CHECK_EQ_INT(cyd_ha_states_json(NULL, NULL, json, sizeof(json)), -2);
    CHECK_EQ_INT(cyd_ha_states_json("sensor.x", NULL, json, sizeof(json)), -1);
    cyd_ha_test_fail_states_snapshot(false);
    // Fault cleared on an empty screen: a genuine "no bound entities" empty array.
    CHECK_EQ_INT(cyd_ha_states_json(NULL, NULL, json, sizeof(json)), 0);
    CHECK_STR(json, "[]");

    // ha_call builds the service URL and a body carrying entity_id; failure is a return code.
    stub_http_reset();
    stub_http_set_response("[]", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_call("light", "toggle", "light.desk_light", NULL), ESP_OK);
    CHECK_STR(stub_http_url(), "http://192.168.1.10:8123/api/services/light/toggle");
    CHECK_CONTAINS(stub_http_post(), "\"entity_id\":\"light.desk_light\"");
    CHECK_STR(stub_http_auth(), "Bearer tok");
    stub_http_set_response("", 0, ESP_FAIL);
    CHECK_EQ_INT(cyd_ha_call("light", "toggle", "light.desk_light", NULL), ESP_FAIL);
    CHECK_EQ_INT(cyd_ha_call("Light", "toggle", "light.x", NULL), ESP_ERR_INVALID_ARG);
}

// M5 scene gap: ha_scenes lists every HA scene (not only screen-bound ones) through one fixed
// POST /api/template request, and the line parser survives anything HA (or a capped capture) sends.
static void check_scenes(void) {
    char json[4096];

    // Full path over the HTTP double: the request is the fixed template, and HA's lines map to the
    // documented [{entity,name}] contract.
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");
    stub_http_reset();
    stub_http_set_response("scene.good_night|Good night\nscene.movie|Movie time\n", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_scenes_json(json, sizeof(json)), 2);
    CHECK_STR(stub_http_url(), "http://192.168.1.10:8123/api/template");
    CHECK_STR(stub_http_auth(), "Bearer tok");
    CHECK_CONTAINS(stub_http_post(), "\"template\"");
    CHECK_CONTAINS(stub_http_post(), "{% for s in states.scene %}");
    CHECK_CONTAINS(stub_http_post(), "{{ s.entity_id }}|{{ s.name }}");
    CHECK_CONTAINS(stub_http_post(), "{{ s.name }}\\n{% endfor %}");
    CHECK_CONTAINS(json, "{\"entity\":\"scene.good_night\",\"name\":\"Good night\"}");
    CHECK_CONTAINS(json, "{\"entity\":\"scene.movie\",\"name\":\"Movie time\"}");

    // An empty 200 body is a real "no scenes" answer, not an error.
    stub_http_reset();
    stub_http_set_response("", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_scenes_json(json, sizeof(json)), 0);
    CHECK_STR(json, "[]");

    // Non-2xx, timeout and a refused connection are structured errors (-1), not a false empty list.
    stub_http_reset();
    stub_http_set_response("scene.x|X\n", 500, ESP_OK);
    CHECK_EQ_INT(cyd_ha_scenes_json(json, sizeof(json)), -1);
    stub_http_set_response("", 0, ESP_ERR_TIMEOUT);
    CHECK_EQ_INT(cyd_ha_scenes_json(json, sizeof(json)), -1);
    stub_http_set_response("", 0, ESP_FAIL);
    CHECK_EQ_INT(cyd_ha_scenes_json(json, sizeof(json)), -1);

    // The pure parser skips malformed lines, keeps pipes inside the name, tolerates CRLF, and drops
    // a truncated final line (a capped capture).
    static const char *MIXED =
        "not a scene\n"
        "scene.read|Reading\n"
        "scene.pipes|A|B|C\n"
        "Scene.Bad|Uppercase\n"
        "scene.crlf|Windows\r\n"
        "scene.tail|no newline";
    CHECK_EQ_INT(cyd_ha_parse_scene_lines(MIXED, strlen(MIXED), json, sizeof(json)), 3);
    CHECK_CONTAINS(json, "\"entity\":\"scene.read\",\"name\":\"Reading\"");
    CHECK_CONTAINS(json, "\"entity\":\"scene.pipes\",\"name\":\"A|B|C\"");
    CHECK_CONTAINS(json, "\"entity\":\"scene.crlf\",\"name\":\"Windows\"");
    CHECK_NOT_CONTAINS(json, "scene.tail");
    CHECK_NOT_CONTAINS(json, "Scene.Bad");

    // A quote in a friendly name is escaped into valid JSON.
    static const char *QUOTED = "scene.q|Say \"hi\"\n";
    CHECK_EQ_INT(cyd_ha_parse_scene_lines(QUOTED, strlen(QUOTED), json, sizeof(json)), 1);
    CHECK_CONTAINS(json, "\"name\":\"Say \\\"hi\\\"\"");

    // Empty input and blank lines are an empty array.
    CHECK_EQ_INT(cyd_ha_parse_scene_lines("", 0, json, sizeof(json)), 0);
    CHECK_STR(json, "[]");
    CHECK_EQ_INT(cyd_ha_parse_scene_lines("\n\n", 2, json, sizeof(json)), 0);
    CHECK_STR(json, "[]");

    // The scene count is capped at 48 even when HA returns more.
    char many[2048];
    size_t many_len = 0;
    for (int i = 0; i < 60; i++) {
        many_len += (size_t)snprintf(many + many_len, sizeof(many) - many_len,
                                     "scene.s%02d|Scene %02d\n", i, i);
    }
    CHECK_EQ_INT(cyd_ha_parse_scene_lines(many, many_len, json, sizeof(json)), 48);
    CHECK_CONTAINS(json, "scene.s47");
    CHECK_NOT_CONTAINS(json, "scene.s48");

    // A buffer too small for even "[]" is refused; one that holds only "[]" is a valid empty list.
    CHECK_EQ_INT(cyd_ha_parse_scene_lines("", 0, json, 2), -1);
    CHECK_EQ_INT(cyd_ha_parse_scene_lines("scene.a|A\n", strlen("scene.a|A\n"), json, 3), 0);
    CHECK_STR(json, "[]");

    // H3: when the per-call template capture cannot be allocated, both scene and entity listing
    // return the existing structured error (-1), never an empty list or a crash.
    cyd_ha_test_fail_template_alloc(true);
    CHECK_EQ_INT(cyd_ha_scenes_json(json, sizeof(json)), -1);
    CHECK_EQ_INT(cyd_ha_entities_json("light", 0, json, sizeof(json)), -1);
    cyd_ha_test_fail_template_alloc(false);
    // The fault clears cleanly: the next call allocates and succeeds again.
    stub_http_reset();
    stub_http_set_response("scene.ok|OK\n", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_scenes_json(json, sizeof(json)), 1);

    // Unconfigured HA has no request to make.
    cyd_ha_test_set("", "");
    CHECK_EQ_INT(cyd_ha_scenes_json(json, sizeof(json)), -1);
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");
}

// A multi_status item may bind a named attribute; that value is read out of the same state body.
// ha_entities: one fixed template per whitelisted domain, a bounded parser, and the same
// structured-error contract as ha_scenes.
static void check_entities(void) {
    char json[4096];
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");

    stub_http_reset();
    stub_http_set_response("light.desk|on|Desk lamp\nlight.floor|off|Floor\n", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_entities_json("light", 0, json, sizeof(json)), 2);
    CHECK_STR(stub_http_url(), "http://192.168.1.10:8123/api/template");
    CHECK_STR(stub_http_auth(), "Bearer tok");
    // The template embeds the whitelisted domain and never caller text.
    CHECK_CONTAINS(stub_http_post(), "{% for s in states.light %}");
    CHECK_CONTAINS(stub_http_post(), "{{ s.entity_id }}|{{ s.state }}|{{ s.name }}");
    CHECK_CONTAINS(json, "\"entity\":\"light.desk\"");
    CHECK_CONTAINS(json, "\"name\":\"Desk lamp\"");
    CHECK_CONTAINS(json, "\"state\":\"on\"");

    // A domain outside the whitelist is refused before any request, not by the template.
    stub_http_reset();
    CHECK_EQ_INT(cyd_ha_entities_json("climate", 0, json, sizeof(json)), -1);
    CHECK_EQ_INT(cyd_ha_entities_json("sensor", 0, json, sizeof(json)), -1);
    CHECK_EQ_INT(cyd_ha_entities_json(NULL, 0, json, sizeof(json)), -1);
    CHECK_EQ_INT(stub_http_call_count(), 0);

    // Every whitelisted domain has its own fixed template.
    static const char *const DOMAINS[] = {"light",   "switch",       "fan",    "cover",
                                          "lock",    "media_player", "vacuum", "scene",
                                          "select",  "input_select", "number", "input_number"};
    for (size_t i = 0; i < sizeof(DOMAINS) / sizeof(DOMAINS[0]); i++) {
        stub_http_reset();
        stub_http_set_response("", 200, ESP_OK);
        CHECK_EQ_INT(cyd_ha_entities_json(DOMAINS[i], 0, json, sizeof(json)), 0);
        char needle[64];
        snprintf(needle, sizeof(needle), "states.%s", DOMAINS[i]);
        CHECK_CONTAINS(stub_http_post(), needle);
    }

    // The pure parser: pipes survive in the name, invalid/truncated lines are skipped, limit caps.
    static const char *MIXED =
        "light.a|on|A\n"
        "light.b|off|B|C\n"
        "Scene.Bad|on|X\n"
        "light.c|on|trunc";
    CHECK_EQ_INT(cyd_ha_parse_entity_lines(MIXED, strlen(MIXED), 0, json, sizeof(json)), 2);
    CHECK_CONTAINS(json, "\"name\":\"B|C\"");
    CHECK_NOT_CONTAINS(json, "light.c");
    CHECK_NOT_CONTAINS(json, "Scene.Bad");
    CHECK_EQ_INT(cyd_ha_parse_entity_lines(MIXED, strlen(MIXED), 1, json, sizeof(json)), 1);

    // A two-field line (the original scene template shape) still parses, with an empty state.
    static const char *TWO = "light.old|Old lamp\n";
    CHECK_EQ_INT(cyd_ha_parse_entity_lines(TWO, strlen(TWO), 0, json, sizeof(json)), 1);
    CHECK_CONTAINS(json, "\"name\":\"Old lamp\"");
    CHECK_CONTAINS(json, "\"state\":\"\"");

    // Quotes in a friendly name stay valid JSON.
    static const char *QUOTED = "light.q|on|Say \"hi\"\n";
    CHECK_EQ_INT(cyd_ha_parse_entity_lines(QUOTED, strlen(QUOTED), 0, json, sizeof(json)), 1);
    CHECK_CONTAINS(json, "\\\"hi\\\"");
    CHECK_EQ_INT(cyd_ha_parse_entity_lines("", 0, 0, json, sizeof(json)), 0);
    CHECK_STR(json, "[]");

    // The list is capped at 48 entries even when HA returns more.
    char many[2048];
    size_t used = 0;
    for (int i = 0; i < 60; i++) {
        used += (size_t)snprintf(many + used, sizeof(many) - used, "light.n%d|on|N%d\n", i, i);
    }
    CHECK_EQ_INT(cyd_ha_parse_entity_lines(many, used, 0, json, sizeof(json)), 48);
    CHECK_EQ_INT(cyd_ha_parse_entity_lines(many, used, 100, json, sizeof(json)), 48);

    // An empty 200 body is a real empty list; non-2xx and transport failures are -1.
    stub_http_reset();
    stub_http_set_response("", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_entities_json("light", 0, json, sizeof(json)), 0);
    CHECK_STR(json, "[]");
    stub_http_reset();
    stub_http_set_response("light.x|on|X\n", 500, ESP_OK);
    CHECK_EQ_INT(cyd_ha_entities_json("light", 0, json, sizeof(json)), -1);
    stub_http_reset();
    stub_http_set_response("", 0, ESP_ERR_TIMEOUT);
    CHECK_EQ_INT(cyd_ha_entities_json("light", 0, json, sizeof(json)), -1);
}

// The poller keeps an entity row's live state, tone and numeric value current, and stays quiet when
// nothing changed.
static void check_entity_poll(void) {
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");
    static const char *ENTITY_SCREEN =
        "{\"rows\":["
        "{\"id\":\"lamp\",\"type\":\"entity\",\"label\":\"Lamp\",\"entity\":\"light.desk\"},"
        "{\"id\":\"vol\",\"type\":\"entity\",\"label\":\"Vol\",\"entity\":\"number.volume\","
        "\"min\":0,\"max\":100,\"step\":5}]}";
    cyd_model_init();
    set_screen(ENTITY_SCREEN);

    stub_http_reset();
    stub_http_set_response("{\"state\":\"on\"}", 200, ESP_OK);
    cyd_ha_test_poll_once();
    cyd_row_t row;
    CHECK(cyd_model_find_row("lamp", &row));
    CHECK_STR(row.value, "on");
    CHECK_EQ_INT(row.tone, CYD_TONE_OK);
    // A number row whose state is not numeric keeps its last value.
    CHECK(cyd_model_find_row("vol", &row));
    CHECK_EQ_INT(row.value_m, 0);
    CHECK_EQ_INT(row.tone, CYD_TONE_OK);

    uint32_t rev = cyd_model_rev();
    stub_http_reset();
    stub_http_set_response("{\"state\":\"on\"}", 200, ESP_OK);
    cyd_ha_test_poll_once();
    CHECK_EQ_INT(cyd_model_rev(), rev);

    stub_http_reset();
    stub_http_set_response("{\"state\":\"42\"}", 200, ESP_OK);
    cyd_ha_test_poll_once();
    CHECK(cyd_model_find_row("vol", &row));
    CHECK_STR(row.value, "42");
    CHECK_EQ_INT(row.value_m, 42000);

    stub_http_reset();
    stub_http_set_response("{\"state\":\"unavailable\"}", 200, ESP_OK);
    cyd_ha_test_poll_once();
    CHECK(cyd_model_find_row("lamp", &row));
    CHECK_STR(row.value, "unavailable");
    CHECK_EQ_INT(row.tone, CYD_TONE_ERR);

    // A failed read keeps the last good value (device_status.ha reports the outage).
    rev = cyd_model_rev();
    stub_http_reset();
    stub_http_set_response("", 0, ESP_FAIL);
    cyd_ha_test_poll_once();
    CHECK_EQ_INT(cyd_model_rev(), rev);
    CHECK(cyd_model_find_row("lamp", &row));
    CHECK_STR(row.value, "unavailable");
}

static void check_attribute(void) {
    static const char *BODY =
        "{\"state\":\"on\",\"attributes\":{\"brightness\":128,"
        "\"friendly_name\":\"Desk \\\"Light\\\"\",\"flag\":true,\"none\":null,"
        "\"temperature\":21.5}}";
    char out[64];
    CHECK(cyd_ha_parse_attribute(BODY, strlen(BODY), "brightness", out, sizeof(out)));
    CHECK_STR(out, "128");
    CHECK(cyd_ha_parse_attribute(BODY, strlen(BODY), "friendly_name", out, sizeof(out)));
    CHECK_STR(out, "Desk \"Light\"");
    CHECK(cyd_ha_parse_attribute(BODY, strlen(BODY), "flag", out, sizeof(out)));
    CHECK_STR(out, "true");
    CHECK(cyd_ha_parse_attribute(BODY, strlen(BODY), "temperature", out, sizeof(out)));
    CHECK_STR(out, "21.5");
    CHECK(!cyd_ha_parse_attribute(BODY, strlen(BODY), "none", out, sizeof(out)));
    CHECK(!cyd_ha_parse_attribute(BODY, strlen(BODY), "missing", out, sizeof(out)));
    CHECK(!cyd_ha_parse_attribute("{\"attributes\":null}", strlen("{\"attributes\":null}"),
                                  "x", out, sizeof(out)));
    CHECK(!cyd_ha_parse_attribute("not json", strlen("not json"), "x", out, sizeof(out)));
    CHECK(!cyd_ha_parse_attribute(BODY, strlen(BODY), "", out, sizeof(out)));
}

// cyd_ha_connected() tracks the most recent HA HTTP call, not whether a row is bound.
static void check_connected(void) {
    char state[48];
    char json[1024];
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");
    CHECK(!cyd_ha_connected());

    stub_http_reset();
    stub_http_set_response("{\"state\":\"on\"}", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_get_state("light.desk_light", state, sizeof(state)), ESP_OK);
    CHECK(cyd_ha_connected());

    stub_http_reset();
    stub_http_set_response("", 0, ESP_FAIL);
    CHECK_EQ_INT(cyd_ha_get_state("light.desk_light", state, sizeof(state)), ESP_FAIL);
    CHECK(!cyd_ha_connected());

    stub_http_reset();
    stub_http_set_response("[]", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_call("light", "toggle", "light.desk_light", NULL), ESP_OK);
    CHECK(cyd_ha_connected());
    stub_http_reset();
    stub_http_set_response("", 500, ESP_OK);
    CHECK_EQ_INT(cyd_ha_call("light", "toggle", "light.desk_light", NULL), ESP_OK);
    CHECK(!cyd_ha_connected());

    stub_http_reset();
    stub_http_set_response("scene.a|A\n", 200, ESP_OK);
    CHECK(cyd_ha_scenes_json(json, sizeof(json)) >= 0);
    CHECK(cyd_ha_connected());
    stub_http_reset();
    stub_http_set_response("", 0, ESP_FAIL);
    CHECK_EQ_INT(cyd_ha_scenes_json(json, sizeof(json)), -1);
    CHECK(!cyd_ha_connected());
}

// H2: the tap path queues the HA service call and returns without doing any I/O. The host drain runs
// the same request the device worker would, and maps a failure to the caller's toast.
static void check_async(void) {
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");
    cyd_ha_test_async_reset();
    stub_http_reset();
    stub_ui_reset_toast();

    // Enqueue is offline: no network request, one job pending.
    CHECK_EQ_INT(cyd_ha_call_async("light", "toggle", "light.desk_light", NULL, "Toggle failed"),
                 ESP_OK);
    CHECK_EQ_INT(stub_http_call_count(), 0);
    CHECK_EQ_INT(cyd_ha_test_async_pending(), 1);
    CHECK_STR(stub_ui_last_toast(), "");

    // Drain builds the same URL/body as the synchronous path and a success raises no toast.
    stub_http_set_response("[]", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_test_async_run_one(), ESP_OK);
    CHECK_STR(stub_http_url(), "http://192.168.1.10:8123/api/services/light/toggle");
    CHECK_CONTAINS(stub_http_post(), "\"entity_id\":\"light.desk_light\"");
    CHECK_STR(stub_http_auth(), "Bearer tok");
    CHECK_STR(stub_ui_last_toast(), "");
    CHECK_EQ_INT(cyd_ha_test_async_pending(), 0);

    // A failed call maps to the toast the caller supplied.
    stub_http_reset();
    stub_http_set_response("", 0, ESP_FAIL);
    CHECK_EQ_INT(cyd_ha_call_async("scene", "turn_on", "scene.movie", NULL, "Scene failed"),
                 ESP_OK);
    CHECK_EQ_INT(cyd_ha_test_async_run_one(), ESP_FAIL);
    CHECK_STR(stub_ui_last_toast(), "Scene failed");

    // A data object merges into the body exactly like the sync path.
    stub_http_reset();
    stub_http_set_response("[]", 200, ESP_OK);
    stub_ui_reset_toast();
    CHECK_EQ_INT(cyd_ha_call_async("climate", "set_temperature", "climate.living",
                                   "{\"temperature\":21.5}", "Set failed"),
                 ESP_OK);
    CHECK_EQ_INT(cyd_ha_test_async_run_one(), ESP_OK);
    CHECK_CONTAINS(stub_http_post(), "\"entity_id\":\"climate.living\"");
    CHECK_CONTAINS(stub_http_post(), "\"temperature\":21.5");

    // The queue is bounded and FIFO; the fifth tap is refused, not silently blocked.
    cyd_ha_test_async_reset();
    for (int i = 0; i < 4; i++) {
        CHECK_EQ_INT(cyd_ha_call_async("light", "toggle", "light.x", NULL, "x"), ESP_OK);
    }
    CHECK_EQ_INT(cyd_ha_test_async_pending(), 4);
    CHECK_EQ_INT(cyd_ha_call_async("light", "toggle", "light.x", NULL, "x"), ESP_ERR_TIMEOUT);
    CHECK_EQ_INT(cyd_ha_test_async_pending(), 4);
    cyd_ha_test_async_reset();

    // ha_event: POST /api/events/<event> with the action's data string; invalid names are refused
    // before anything is queued; empty data sends an empty object.
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");
    cyd_ha_test_async_reset();
    stub_http_reset();
    stub_http_set_response("[]", 200, ESP_OK);
    stub_ui_reset_toast();
    CHECK_EQ_INT(cyd_ha_event_async("cyd_trigger", "start_build", "Event failed"), ESP_OK);
    CHECK_EQ_INT(stub_http_call_count(), 0);
    CHECK_EQ_INT(cyd_ha_test_async_pending(), 1);
    CHECK_EQ_INT(cyd_ha_test_async_run_one(), ESP_OK);
    CHECK_STR(stub_http_url(), "http://192.168.1.10:8123/api/events/cyd_trigger");
    CHECK_CONTAINS(stub_http_post(), "\"data\":\"start_build\"");
    CHECK_STR(stub_http_auth(), "Bearer tok");
    CHECK_STR(stub_ui_last_toast(), "");
    stub_http_reset();
    stub_http_set_response("[]", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_event_async("cyd_trigger", "", NULL), ESP_OK);
    CHECK_EQ_INT(cyd_ha_test_async_run_one(), ESP_OK);
    CHECK_STR(stub_http_post(), "{}");
    // Quotes, backslashes and control characters are escaped; the body stays valid JSON even when
    // every one of the 40 payload chars needs a 6-byte \u escape.
    stub_http_reset();
    stub_http_set_response("[]", 200, ESP_OK);
    CHECK_EQ_INT(cyd_ha_event_async("cyd_trigger", "a\"b\\c\nd", NULL), ESP_OK);
    CHECK_EQ_INT(cyd_ha_test_async_run_one(), ESP_OK);
    CHECK_STR(stub_http_post(), "{\"data\":\"a\\\"b\\\\c\\nd\"}");
    stub_http_reset();
    stub_http_set_response("[]", 200, ESP_OK);
    {
        char ctrl[CYD_DATA_LEN];
        memset(ctrl, 0x01, 40);
        ctrl[40] = '\0';
        CHECK_EQ_INT(cyd_ha_event_async("cyd_trigger", ctrl, NULL), ESP_OK);
        CHECK_EQ_INT(cyd_ha_test_async_run_one(), ESP_OK);
        CHECK(strlen(stub_http_post()) > 240); // full 40 x 6-byte escapes, not truncated
        CHECK_CONTAINS(stub_http_post(), "\"data\":\"\\u0001\\u0001");
        CHECK_EQ_INT(stub_http_post()[strlen(stub_http_post()) - 2], '\"');
    }
    CHECK_EQ_INT(cyd_ha_event_async("Bad-Name", "", NULL), ESP_ERR_INVALID_ARG);
    CHECK_EQ_INT(cyd_ha_event_async("cyd/../x", "", NULL), ESP_ERR_INVALID_ARG);
    CHECK_EQ_INT(cyd_ha_event_async(NULL, "", NULL), ESP_ERR_INVALID_ARG);
    {
        char long_data[64];
        memset(long_data, 'a', 41); // 41 chars > the 40-char data cap
        long_data[41] = '\0';
        CHECK_EQ_INT(cyd_ha_event_async("cyd_trigger", long_data, NULL), ESP_ERR_INVALID_ARG);
        long_data[40] = '\0'; // exactly 40 is accepted
        CHECK_EQ_INT(cyd_ha_event_async("cyd_trigger", long_data, NULL), ESP_OK);
        cyd_ha_test_async_reset();
    }
    CHECK_EQ_INT(cyd_ha_test_async_pending(), 0);
    cyd_ha_test_async_reset();

    // Unconfigured and invalid components are refused before anything is queued.
    cyd_ha_test_set("", "");
    CHECK_EQ_INT(cyd_ha_call_async("light", "toggle", "light.x", NULL, "x"),
                 ESP_ERR_INVALID_STATE);
    CHECK_EQ_INT(cyd_ha_event_async("cyd_trigger", "", NULL), ESP_ERR_INVALID_STATE);
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");
    CHECK_EQ_INT(cyd_ha_call_async("Light", "toggle", "light.x", NULL, "x"),
                 ESP_ERR_INVALID_ARG);
    CHECK_EQ_INT(cyd_ha_call_async("light", "toggle", "light/x", NULL, "x"),
                 ESP_ERR_INVALID_ARG);
    CHECK_EQ_INT(cyd_ha_test_async_pending(), 0);
}

static void set_screen(const char *doc) {
    char err[128] = "";
    CHECK_EQ_INT(cyd_model_set_json(doc, strlen(doc), err, sizeof(err)), ESP_OK);
}

// The poller fills climate runtime values (current/target/range/unit) and multi_status items, with
// no rev churn when nothing changed.
static void check_poll(void) {
    cyd_ha_test_set("http://192.168.1.10:8123", "tok");

    static const char *CLIMATE_SCREEN =
        "{\"rows\":[{\"id\":\"c\",\"type\":\"climate\",\"label\":\"Living\","
        "\"entity\":\"climate.living\"}]}";
    static const char *CLIMATE_BODY =
        "{\"state\":\"heat\",\"attributes\":{\"current_temperature\":21.5,\"temperature\":22,"
        "\"min_temp\":16,\"max_temp\":28,\"target_temp_step\":0.5,"
        "\"unit_of_measurement\":\"C\"}}";
    cyd_model_init();
    set_screen(CLIMATE_SCREEN);
    CHECK_EQ_INT(cyd_model_rev(), 1);

    stub_http_reset();
    stub_http_set_response(CLIMATE_BODY, 200, ESP_OK);
    cyd_ha_test_poll_once();
    CHECK(cyd_ha_connected());
    CHECK_EQ_INT(cyd_model_rev(), 2);
    cyd_row_t row;
    CHECK(cyd_model_find_row("c", &row));
    CHECK_EQ_INT(row.climate.current_value_m, 21500);
    CHECK_EQ_INT(row.climate.target_value_m, 22000);
    CHECK_STR(row.climate.current_unit, "C");
    CHECK_STR(row.unit, "C");
    CHECK_EQ_INT(row.min_m, 16000);
    CHECK_EQ_INT(row.max_m, 28000);
    CHECK_EQ_INT(row.step_m, 500);

    // The same values again are not a state change.
    stub_http_reset();
    stub_http_set_response(CLIMATE_BODY, 200, ESP_OK);
    cyd_ha_test_poll_once();
    CHECK_EQ_INT(cyd_model_rev(), 2);

    // A failed poll keeps the last good values and clears the connected flag.
    stub_http_reset();
    stub_http_set_response("", 0, ESP_FAIL);
    cyd_ha_test_poll_once();
    CHECK(!cyd_ha_connected());
    CHECK_EQ_INT(cyd_model_rev(), 2);
    CHECK(cyd_model_find_row("c", &row));
    CHECK_EQ_INT(row.climate.current_value_m, 21500);

    static const char *MULTI_SCREEN =
        "{\"rows\":[{\"id\":\"m\",\"type\":\"multi_status\",\"label\":\"Today\",\"items\":["
        "{\"label\":\"A\",\"entity\":\"sensor.a\"},"
        "{\"label\":\"B\",\"entity\":\"sensor.b\",\"attr\":\"brightness\"},"
        "{\"label\":\"C\",\"value\":\"static\"}]}]}";
    static const char *MULTI_BODY =
        "{\"state\":\"on\",\"attributes\":{\"brightness\":128}}";
    cyd_model_init();
    set_screen(MULTI_SCREEN);
    CHECK_EQ_INT(cyd_model_rev(), 1);
    stub_http_reset();
    stub_http_set_response(MULTI_BODY, 200, ESP_OK);
    cyd_ha_test_poll_once();
    CHECK_EQ_INT(cyd_model_rev(), 3);  // one bump per changed item
    CHECK_EQ_INT(stub_http_call_count(), 2);  // static item is not polled
    CHECK(cyd_model_find_row("m", &row));
    CHECK_STR(row.multi_items[0].value, "on");
    CHECK_STR(row.multi_items[1].value, "128");
    CHECK_STR(row.multi_items[2].value, "static");

    stub_http_reset();
    stub_http_set_response(MULTI_BODY, 200, ESP_OK);
    cyd_ha_test_poll_once();
    CHECK_EQ_INT(cyd_model_rev(), 3);
    CHECK_EQ_INT(stub_http_call_count(), 2);

    // At most 8 entities are polled, even when multi_status items add up to more.
    static const char *MANY =
        "{\"rows\":["
        "{\"id\":\"m1\",\"type\":\"multi_status\",\"label\":\"1\",\"items\":["
        "{\"label\":\"a\",\"entity\":\"sensor.a1\"},{\"label\":\"b\",\"entity\":\"sensor.a2\"},"
        "{\"label\":\"c\",\"entity\":\"sensor.a3\"}]},"
        "{\"id\":\"m2\",\"type\":\"multi_status\",\"label\":\"2\",\"items\":["
        "{\"label\":\"a\",\"entity\":\"sensor.b1\"},{\"label\":\"b\",\"entity\":\"sensor.b2\"},"
        "{\"label\":\"c\",\"entity\":\"sensor.b3\"}]},"
        "{\"id\":\"m3\",\"type\":\"multi_status\",\"label\":\"3\",\"items\":["
        "{\"label\":\"a\",\"entity\":\"sensor.c1\"},{\"label\":\"b\",\"entity\":\"sensor.c2\"},"
        "{\"label\":\"c\",\"entity\":\"sensor.c3\"}]}]}";
    cyd_model_init();
    set_screen(MANY);
    stub_http_reset();
    stub_http_set_response("{\"state\":\"x\"}", 200, ESP_OK);
    cyd_ha_test_poll_once();
    CHECK_EQ_INT(stub_http_call_count(), 8);
}

int main(void) {
    check_request_charset();
    check_parse();
    check_format();
    check_config();
    check_http();
    check_async();
    check_scenes();
    check_entities();
    check_entity_poll();
    check_attribute();
    check_connected();
    check_poll();
    TEST_SUMMARY();
}
