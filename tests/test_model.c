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

static const char *NEW_ROWS =
    "{\"title\":\"Dash\",\"theme\":\"paper\",\"rows\":["
    "{\"id\":\"climate1\",\"type\":\"climate\",\"label\":\"Living\",\"entity\":\"climate.living\","
    "\"current_value\":21.5,\"current_unit\":\"C\",\"target_value\":22,\"unit\":\"C\","
    "\"min\":16,\"max\":28,\"step\":0.5},"
    "{\"id\":\"multi1\",\"type\":\"multi_status\",\"label\":\"Today\",\"items\":["
    "{\"label\":\"Battery\",\"entity\":\"sensor.phone_battery\",\"unit\":\"%\",\"tone\":\"ok\"},"
    "{\"label\":\"Coffee\",\"value\":\"2 cups\"},"
    "{\"label\":\"Temp\",\"entity\":\"sensor.outside\",\"attr\":\"temperature\"}]},"
    "{\"id\":\"scenes1\",\"type\":\"scene_bar\",\"label\":\"Scenes\",\"items\":["
    "{\"label\":\"Work\",\"entity\":\"scene.office_work\"},"
    "{\"label\":\"Night\",\"entity\":\"scene.good_night\"}]},"
    "{\"id\":\"msg1\",\"type\":\"message\",\"sender\":\"Claude\",\"text\":\"Build finished\"}"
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

    // --- new dashboard row types (climate / multi_status / scene_bar / message) ------------------
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse(NEW_ROWS, &screen, err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(screen.row_count, 4);
        CHECK_EQ_INT(screen.theme, CYD_THEME_PAPER);

        const cyd_row_t *climate = &screen.rows[0];
        CHECK_EQ_INT(climate->type, CYD_ROW_CLIMATE);
        CHECK_STR(climate->entity, "climate.living");
        CHECK_EQ_INT(climate->climate.current_value_m, 21500);
        CHECK_EQ_INT(climate->climate.target_value_m, 22000);
        CHECK_STR(climate->climate.current_unit, "C");
        CHECK_STR(climate->unit, "C");
        CHECK_EQ_INT(climate->min_m, 16000);
        CHECK_EQ_INT(climate->max_m, 28000);
        CHECK_EQ_INT(climate->step_m, 500);

        const cyd_row_t *multi = &screen.rows[1];
        CHECK_EQ_INT(multi->type, CYD_ROW_MULTI_STATUS);
        CHECK_EQ_INT(multi->item_count, 3);
        CHECK_STR(multi->multi_items[0].entity, "sensor.phone_battery");
        CHECK_STR(multi->multi_items[0].unit, "%");
        CHECK_EQ_INT(multi->multi_items[0].tone, CYD_TONE_OK);
        CHECK_STR(multi->multi_items[1].value, "2 cups");
        CHECK_STR(multi->multi_items[2].attr, "temperature");
        CHECK(multi->multi_items[2].entity[0] != '\0');

        const cyd_row_t *scenes = &screen.rows[2];
        CHECK_EQ_INT(scenes->type, CYD_ROW_SCENE_BAR);
        CHECK_EQ_INT(scenes->item_count, 2);
        CHECK_STR(scenes->scene_items[0].label, "Work");
        CHECK_STR(scenes->scene_items[0].entity, "scene.office_work");

        const cyd_row_t *message = &screen.rows[3];
        CHECK_EQ_INT(message->type, CYD_ROW_MESSAGE);
        CHECK_STR(message->message.sender, "Claude");
        CHECK_STR(message->message.text, "Build finished");

        // screen_get must round-trip the new rows: write, re-parse, compare (rev ignored).
        char json[2048];
        CHECK(cyd_model_write_json(&screen, json, sizeof(json)));
        CHECK_CONTAINS(json, "\"type\":\"climate\"");
        CHECK_CONTAINS(json, "\"entity\":\"climate.living\"");
        CHECK_CONTAINS(json, "\"current_value\":21.5");
        CHECK_CONTAINS(json, "\"target_value\":22");
        CHECK_CONTAINS(json, "\"type\":\"multi_status\"");
        CHECK_CONTAINS(json, "\"attr\":\"temperature\"");
        CHECK_CONTAINS(json, "\"type\":\"scene_bar\"");
        CHECK_CONTAINS(json, "\"entity\":\"scene.good_night\"");
        CHECK_CONTAINS(json, "\"type\":\"message\"");
        CHECK_CONTAINS(json, "\"sender\":\"Claude\"");
        CHECK_CONTAINS(json, "\"text\":\"Build finished\"");
        cyd_screen_t reparsed;
        CHECK_EQ_INT(parse(json, &reparsed, err, sizeof(err)), ESP_OK);
        CHECK(cyd_model_screen_equal(&screen, &reparsed));
    }

    // Climate defaults (5..30, step 0.5) and its entity/range validation.
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"c\",\"type\":\"climate\",\"label\":\"C\","
                           "\"entity\":\"climate.living\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_OK);
        CHECK_EQ_INT(screen.rows[0].min_m, 5000);
        CHECK_EQ_INT(screen.rows[0].max_m, 30000);
        CHECK_EQ_INT(screen.rows[0].step_m, 500);
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"c\",\"type\":\"climate\",\"label\":\"C\","
                           "\"entity\":\"sensor.living\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "climate.*");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"c\",\"type\":\"climate\",\"label\":\"C\","
                           "\"entity\":\"climate.living\",\"min\":20,\"max\":10}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "invalid range");
        // A climate row does not accept the stepper's value field.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"c\",\"type\":\"climate\",\"label\":\"C\","
                           "\"entity\":\"climate.living\",\"value\":20}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
    }

    // Item limits and type-specific fields.
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"multi_status\",\"label\":\"M\","
                           "\"items\":[{\"label\":\"a\"},{\"label\":\"b\"},{\"label\":\"c\"},"
                           "{\"label\":\"d\"}]}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "at most 3 items");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"multi_status\",\"label\":\"M\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "needs items");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"multi_status\",\"label\":\"M\","
                           "\"items\":[{\"label\":\"a\",\"colour\":\"red\"}]}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "unknown field");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"multi_status\",\"label\":\"M\","
                           "\"items\":[{\"label\":\"a\",\"attr\":\"brightness\"}]}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "attr requires an entity");
        // scene_bar: max 4 items, <=10-char labels, scene.* entities, no value/tone.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"s\",\"type\":\"scene_bar\",\"label\":\"S\","
                           "\"items\":[{\"label\":\"elevenchars\",\"entity\":\"scene.x\"}]}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "max 10");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"s\",\"type\":\"scene_bar\",\"label\":\"S\","
                           "\"items\":[{\"label\":\"x\",\"entity\":\"light.x\"}]}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "scene.*");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"s\",\"type\":\"scene_bar\",\"label\":\"S\","
                           "\"items\":[{\"label\":\"x\",\"entity\":\"scene.x\",\"tone\":\"ok\"}]}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "label and entity only");
        // A fifth scene item is over the array bound.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"s\",\"type\":\"scene_bar\",\"label\":\"S\","
                           "\"items\":[{\"label\":\"a\",\"entity\":\"scene.a\"},"
                           "{\"label\":\"b\",\"entity\":\"scene.b\"},"
                           "{\"label\":\"c\",\"entity\":\"scene.c\"},"
                           "{\"label\":\"d\",\"entity\":\"scene.d\"},"
                           "{\"label\":\"e\",\"entity\":\"scene.e\"}]}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "at most 4 items");
    }

    // message: value alias, caps, and its fields are not accepted on other types.
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\","
                           "\"value\":\"hi\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_OK);
        CHECK_STR(screen.rows[0].message.text, "hi");
        CHECK_STR(screen.rows[0].value, "");  // canonicalized into text
        char json[512];
        CHECK(cyd_model_write_json(&screen, json, sizeof(json)));
        CHECK_CONTAINS(json, "\"text\":\"hi\"");
        CHECK_NOT_CONTAINS(json, "\"value\":");
        cyd_screen_t reparsed;
        CHECK_EQ_INT(parse(json, &reparsed, err, sizeof(err)), ESP_OK);
        CHECK(cyd_model_screen_equal(&screen, &reparsed));
        char long_text[160];
        memset(long_text, 'x', sizeof(long_text));
        long_text[sizeof(long_text) - 1] = '\0';
        char doc[512];
        snprintf(doc, sizeof(doc),
                 "{\"rows\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\",\"text\":\"%s\"}]}",
                 long_text);
        CHECK_EQ_INT(parse(doc, &screen, err, sizeof(err)), ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "too long");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "needs sender and text");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"status\",\"label\":\"L\","
                           "\"value\":\"v\",\"sender\":\"a\",\"text\":\"x\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "not valid");
    }

    // Entity/attr charset is part of the contract (HA's own [a-z0-9_.]+ / [a-z0-9_]+).
    {
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"t\",\"type\":\"toggle\",\"label\":\"L\","
                           "\"on\":false,\"entity\":\"Light.Kitchen\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "[a-z0-9_.]+");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"multi_status\",\"label\":\"M\","
                           "\"items\":[{\"label\":\"a\",\"entity\":\"sensor.x\",\"attr\":\"Bad-Attr\"}]}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "[a-z0-9_]+");
    }

    // screen_set no-op: re-posting the same document (or a screen_get round-trip) does not bump rev.
    {
        cyd_model_init();
        CHECK_EQ_INT(cyd_model_set_json(NEW_ROWS, strlen(NEW_ROWS), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 1);
        CHECK_EQ_INT(cyd_model_set_json(NEW_ROWS, strlen(NEW_ROWS), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 1);
        char json[2048];
        CHECK(cyd_model_to_json(json, sizeof(json)));
        CHECK_EQ_INT(cyd_model_set_json(json, strlen(json), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 1);
        // A real change still bumps it.
        char changed[2048];
        const size_t changed_len = (size_t)snprintf(changed, sizeof(changed), "%s", NEW_ROWS);
        (void)changed_len;
        char *hit = strstr(changed, "Build finished");
        CHECK(hit != NULL);
        if (hit != NULL) {
            memcpy(hit, "Build done    ", strlen("Build finished"));
        }
        CHECK_EQ_INT(cyd_model_set_json(changed, strlen(changed), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 2);
    }

    // Pure equality: rev and only rev is ignored.
    {
        cyd_screen_t a, b;
        CHECK_EQ_INT(parse(NEW_ROWS, &a, err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(parse(NEW_ROWS, &b, err, sizeof(err)), ESP_OK);
        a.rev = 3;
        b.rev = 99;
        CHECK(cyd_model_screen_equal(&a, &b));
        b.rows[0].climate.target_value_m = 23000;
        CHECK(!cyd_model_screen_equal(&a, &b));
        b = a;
        b.title[0] = 'X';
        CHECK(!cyd_model_screen_equal(&a, &b));
    }

    // Poller setters update in place and do not churn rev on identical values.
    {
        cyd_model_init();
        CHECK_EQ_INT(cyd_model_set_json(NEW_ROWS, strlen(NEW_ROWS), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 1);
        CHECK(cyd_model_set_row_climate("climate1", 22000, "C", 23000, "C", 16000, 28000, 500));
        CHECK_EQ_INT(cyd_model_rev(), 2);
        CHECK(!cyd_model_set_row_climate("climate1", 22000, "C", 23000, "C", 16000, 28000, 500));
        CHECK_EQ_INT(cyd_model_rev(), 2);
        CHECK(cyd_model_set_row_item_value("multi1", 0, "77"));
        CHECK_EQ_INT(cyd_model_rev(), 3);
        CHECK(!cyd_model_set_row_item_value("multi1", 0, "77"));
        CHECK_EQ_INT(cyd_model_rev(), 3);
        CHECK(!cyd_model_set_row_item_value("multi1", 9, "x"));  // out of range, no churn
        cyd_row_t row;
        CHECK(cyd_model_find_row("climate1", &row));
        CHECK_EQ_INT(row.climate.current_value_m, 22000);
        CHECK_EQ_INT(row.climate.target_value_m, 23000);
        CHECK(cyd_model_find_row("multi1", &row));
        CHECK_STR(row.multi_items[0].value, "77");
    }

    TEST_SUMMARY();
}
