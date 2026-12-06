// model_json.c (parse/validate/write) and model.c (fixed-array model, patch, monotonic rev).
// The contract's limits live here, so every rejection is asserted to change nothing.
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "model.h"
#include "test.h"

static const char *VALID_SCREEN =
    "{\"title\":\"Home\",\"rows\":["
    "{\"id\":\"living\",\"type\":\"status\",\"label\":\"Living\",\"value\":\"21.5\",\"unit\":\"C\","
    "\"tone\":\"ok\",\"entity\":\"sensor.t\"},"
    "{\"id\":\"klight\",\"type\":\"toggle\",\"label\":\"Kitchen\",\"on\":true,"
    "\"entity\":\"light.kitchen\"},"
    "{\"id\":\"setp\",\"type\":\"stepper\",\"label\":\"Setpoint\",\"value\":21.0,\"min\":16,"
    "\"max\":28,\"step\":0.5,\"unit\":\"C\",\"entity\":\"climate.living\","
    "\"service\":\"climate.set_temperature\",\"field\":\"temperature\"},"
    "{\"id\":\"scene\",\"type\":\"action\",\"label\":\"Night\","
    "\"action\":{\"kind\":\"ha_scene\",\"entity\":\"scene.night\"}},"
    "{\"id\":\"yes\",\"type\":\"action\",\"label\":\"Yes\","
    "\"action\":{\"kind\":\"event\",\"event\":\"reply\",\"data\":\"yes\"}}"
    "]}";

static esp_err_t parse(const char *json, cyd_screen_t *out, char *err, size_t err_cap) {
    return cyd_model_parse_json(json, strlen(json), out, err, err_cap);
}

int main(void) {
    char err[160];

    // A valid screen: types, number scaling, defaults, and the writer round-trip.
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse(VALID_SCREEN, &screen, err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(screen.row_count, 5);
        CHECK_STR(screen.title, "Home");
        CHECK_STR(screen.rows[0].value, "21.5");
        CHECK_EQ_INT(screen.rows[0].value_m, 21500);
        CHECK_EQ_INT(screen.rows[0].tone, CYD_TONE_OK);
        CHECK(screen.rows[1].on);
        CHECK_EQ_INT(screen.rows[2].value_m, 21000);
        CHECK_EQ_INT(screen.rows[2].min_m, 16000);
        CHECK_EQ_INT(screen.rows[2].max_m, 28000);
        CHECK_EQ_INT(screen.rows[2].step_m, 500);
        CHECK_EQ_INT(screen.rows[3].action.kind, CYD_ACTION_HA_SCENE);
        CHECK_STR(screen.rows[3].action.domain, "scene");
        CHECK_STR(screen.rows[3].action.service, "turn_on");
        CHECK_EQ_INT(screen.rows[4].action.kind, CYD_ACTION_EVENT);
        CHECK_STR(screen.rows[4].action.data, "yes");

        char json[2048];
        CHECK(cyd_model_write_json(&screen, json, sizeof(json)));
        CHECK_CONTAINS(json, "\"title\":\"Home\"");
        CHECK_CONTAINS(json, "\"type\":\"stepper\"");
        CHECK_CONTAINS(json, "\"value\":21");
        CHECK_CONTAINS(json, "\"min\":16");
        CHECK_CONTAINS(json, "\"step\":0.5");
        CHECK_CONTAINS(json, "\"action\":{\"kind\":\"ha_scene\"");
        // A buffer one byte short must fail rather than truncate into invalid JSON.
        char tiny[16];
        CHECK(!cyd_model_write_json(&screen, tiny, sizeof(tiny)));
    }

    // More than 8 rows is rejected.
    {
        char doc[2048];
        size_t used = (size_t)snprintf(doc, sizeof(doc), "{\"title\":\"T\",\"rows\":[");
        for (int i = 0; i < 9; i++) {
            used += (size_t)snprintf(doc + used, sizeof(doc) - used,
                                     "%s{\"id\":\"r%d\",\"type\":\"status\",\"label\":\"L\",\"value\":\"v\"}",
                                     i == 0 ? "" : ",", i);
        }
        snprintf(doc + used, sizeof(doc) - used, "]}");
        cyd_screen_t screen;
        CHECK_EQ_INT(parse(doc, &screen, err, sizeof(err)), ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "at most 8 rows");
    }

    // Title over 32 chars, duplicate ids, unknown field, missing type, bad id.
    {
        char doc[512];
        snprintf(doc, sizeof(doc),
                 "{\"title\":\"0123456789012345678901234567890123\",\"rows\":["
                 "{\"id\":\"a\",\"type\":\"status\",\"label\":\"L\",\"value\":\"v\"}]}");
        cyd_screen_t screen;
        CHECK_EQ_INT(parse(doc, &screen, err, sizeof(err)), ESP_ERR_INVALID_ARG);
    }
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"title\":\"T\",\"rows\":["
                           "{\"id\":\"a\",\"type\":\"status\",\"label\":\"L\",\"value\":\"v\"},"
                           "{\"id\":\"a\",\"type\":\"status\",\"label\":\"L\",\"value\":\"v\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "duplicate row id");
    }
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"title\":\"T\",\"rows\":["
                           "{\"id\":\"a\",\"type\":\"status\",\"colour\":\"red\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "unknown field");
    }
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"title\":\"T\",\"rows\":[{\"id\":\"a\",\"label\":\"L\"}]}", &screen,
                           err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "missing type");
    }
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"title\":\"T\",\"rows\":["
                           "{\"id\":\"Bad\",\"type\":\"status\",\"label\":\"L\",\"value\":\"v\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "lowercase");
    }

    // Stepper needs entity/service/field and a sane range.
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"title\":\"T\",\"rows\":["
                           "{\"id\":\"s\",\"type\":\"stepper\",\"label\":\"S\",\"value\":1,"
                           "\"min\":0,\"max\":10,\"step\":1,\"entity\":\"climate.x\","
                           "\"service\":\"climate.set_temperature\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "needs entity, service and field");
    }
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"title\":\"T\",\"rows\":["
                           "{\"id\":\"s\",\"type\":\"stepper\",\"label\":\"S\",\"value\":1,"
                           "\"min\":10,\"max\":10,\"step\":1,\"entity\":\"climate.x\","
                           "\"service\":\"climate.set_temperature\",\"field\":\"temperature\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "invalid range");
    }

    // Size and malformed input.
    {
        cyd_screen_t screen;
        char big[3200];
        memset(big, ' ', sizeof(big));
        CHECK_EQ_INT(cyd_model_parse_json(big, sizeof(big), &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_SIZE);
    }
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("", &screen, err, sizeof(err)), ESP_ERR_INVALID_SIZE);
        CHECK_EQ_INT(parse("not json", &screen, err, sizeof(err)), ESP_ERR_INVALID_ARG);
        CHECK_EQ_INT(parse("{\"title\":\"T\",\"rows\":[]}", &screen, err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(parse("{\"title\":\"T\",\"rows\":[{\"id\":\"a\",\"type\":\"status\","
                           "\"label\":\"L\",\"value\":\"v\"}]} trailing",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "trailing data");
    }

    // model.c: monotonic rev across set/set_json/patch, and patch semantics.
    {
        cyd_model_init();
        cyd_screen_t screen;
        memset(&screen, 0, sizeof(screen));
        snprintf(screen.title, sizeof(screen.title), "T");
        screen.row_count = 1;
        screen.rows[0].type = CYD_ROW_STATUS;
        snprintf(screen.rows[0].id, sizeof(screen.rows[0].id), "a");
        snprintf(screen.rows[0].label, sizeof(screen.rows[0].label), "A");
        snprintf(screen.rows[0].value, sizeof(screen.rows[0].value), "1");

        cyd_model_set(&screen);
        CHECK_EQ_INT(cyd_model_rev(), 1);
        cyd_model_set(&screen);
        CHECK_EQ_INT(cyd_model_rev(), 2);

        CHECK_EQ_INT(cyd_model_set_json(VALID_SCREEN, strlen(VALID_SCREEN), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 3);

        cyd_row_patch_t patch = {0};
        patch.has_value = true;
        snprintf(patch.value, sizeof(patch.value), "21.5"); // same value: no rev churn
        CHECK(cyd_model_patch_row("living", &patch, err, sizeof(err)));
        CHECK_EQ_INT(cyd_model_rev(), 3);

        snprintf(patch.value, sizeof(patch.value), "22.0");
        CHECK(cyd_model_patch_row("living", &patch, err, sizeof(err)));
        CHECK_EQ_INT(cyd_model_rev(), 4);

        cyd_row_t row;
        CHECK(cyd_model_find_row("living", &row));
        CHECK_STR(row.value, "22.0");
        CHECK(!cyd_model_find_row("nope", &row));

        CHECK(!cyd_model_patch_row("nope", &patch, err, sizeof(err)));
        CHECK_CONTAINS(err, "unknown row id");
    }

    TEST_SUMMARY();
}
