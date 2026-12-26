// model_json.c (parse/validate/write) and model.c (fixed-array model, patch, monotonic rev).
// The contract's limits live here, so every rejection is asserted to change nothing.
#include <stdio.h>
#include <string.h>

#include "clock_stub.h"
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

    // Generic entity rows: domain inference, select options, number range, round-trip and the
    // type-specific rejections that keep one row shape from accepting another's fields.
    {
        static const char *ENTITY_SCREEN =
            "{\"title\":\"Office\",\"rows\":["
            "{\"id\":\"lamp\",\"type\":\"entity\",\"label\":\"Desk lamp\",\"entity\":\"light.desk\","
            "\"value\":\"on\",\"tone\":\"ok\"},"
            "{\"id\":\"blind\",\"type\":\"entity\",\"label\":\"Blind\","
            "\"entity\":\"cover.office_blind\",\"domain\":\"cover\"},"
            "{\"id\":\"mode\",\"type\":\"entity\",\"label\":\"Mode\","
            "\"entity\":\"input_select.office_mode\",\"options\":[\"Work\",\"Movie night\"]},"
            "{\"id\":\"vol\",\"type\":\"entity\",\"label\":\"Volume\","
            "\"entity\":\"number.office_volume\",\"min\":5,\"max\":60,\"step\":5,\"value\":\"40\"}"
            "]}";
        cyd_screen_t screen;
        CHECK_EQ_INT(parse(ENTITY_SCREEN, &screen, err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(screen.row_count, 4);
        CHECK_EQ_INT(screen.rows[0].type, CYD_ROW_ENTITY);
        CHECK_STR(screen.rows[0].value, "on");
        CHECK_EQ_INT(screen.rows[0].tone, CYD_TONE_OK);
        CHECK_EQ_INT(screen.rows[2].item_count, 2);
        CHECK_STR(screen.rows[2].entity_options[1].label, "Movie night");
        CHECK_EQ_INT(screen.rows[3].min_m, 5000);
        CHECK_EQ_INT(screen.rows[3].max_m, 60000);
        CHECK_EQ_INT(screen.rows[3].step_m, 5000);
        CHECK_EQ_INT(screen.rows[3].value_m, 40000);

        char json[2048];
        CHECK(cyd_model_write_json(&screen, json, sizeof(json)));
        CHECK_CONTAINS(json, "\"type\":\"entity\"");
        CHECK_CONTAINS(json, "\"entity\":\"light.desk\"");
        CHECK_CONTAINS(json, "\"options\":[\"Work\",\"Movie night\"]");
        CHECK_CONTAINS(json, "\"min\":5");
        CHECK_CONTAINS(json, "\"step\":5");
        cyd_screen_t again;
        CHECK_EQ_INT(parse(json, &again, err, sizeof(err)), ESP_OK);
        CHECK(cyd_model_screen_equal(&screen, &again));

        // A number row without a range gets the documented defaults; a select keeps its options.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"n\",\"type\":\"entity\",\"label\":\"N\","
                           "\"entity\":\"input_number.x\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_OK);
        CHECK_EQ_INT(screen.rows[0].min_m, 0);
        CHECK_EQ_INT(screen.rows[0].max_m, 100000);
        CHECK_EQ_INT(screen.rows[0].step_m, 1000);
    }
    {
        // Unsupported domain (climate has its own row; sensor is not controllable).
        cyd_screen_t screen;
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"c\",\"type\":\"entity\",\"label\":\"C\","
                           "\"entity\":\"climate.living\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "not supported");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"s\",\"type\":\"entity\",\"label\":\"S\","
                           "\"entity\":\"sensor.x\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        // A stated domain that contradicts the entity prefix is rejected.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"l\",\"type\":\"entity\",\"label\":\"L\","
                           "\"entity\":\"light.x\",\"domain\":\"switch\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "does not match");
        // A select with no options cannot be driven from the sheet.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"entity\",\"label\":\"M\","
                           "\"entity\":\"select.mode\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "needs 1-4 options");
        // options only make sense on a select.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"l\",\"type\":\"entity\",\"label\":\"L\","
                           "\"entity\":\"light.x\",\"options\":[\"A\"]}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "options are only valid");
        // min/max/step only on a number row.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"l\",\"type\":\"entity\",\"label\":\"L\","
                           "\"entity\":\"light.x\",\"min\":1,\"max\":9,\"step\":1}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "only valid on a number row");
        // A number range that is empty is rejected.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"n\",\"type\":\"entity\",\"label\":\"N\","
                           "\"entity\":\"number.x\",\"min\":10,\"max\":10,\"step\":1}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        // An option that would break the JSON body is rejected at parse time.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"entity\",\"label\":\"M\","
                           "\"entity\":\"select.mode\",\"options\":[\"a\\\"b\"]}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "must not contain");
        // A shared field from another row shape is rejected, not silently ignored.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"l\",\"type\":\"entity\",\"label\":\"L\","
                           "\"entity\":\"light.x\",\"on\":true}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "entity row");
        // An entity row without an entity is meaningless.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"l\",\"type\":\"entity\",\"label\":\"L\"}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "needs an entity");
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
    {        cyd_model_init();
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

    // --- screen_edit: the small-body edit document (set/replace/delete/clear/title/theme, no-op) ---
    {
        cyd_model_init();
        CHECK_EQ_INT(cyd_model_set_json(NEW_ROWS, strlen(NEW_ROWS), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 1);
        CHECK_EQ_INT(cyd_model_row_count(), 4);
        CHECK_EQ_INT(cyd_model_struct_gen(), 1);

        // A set row with an existing id replaces it in place: same position, same row count.
        CHECK_EQ_INT(cyd_model_edit_json(
                         "{\"set\":[{\"id\":\"climate1\",\"type\":\"climate\",\"label\":\"Living\","
                         "\"entity\":\"climate.living\",\"current_value\":22.5,\"current_unit\":\"C\","
                         "\"target_value\":23,\"unit\":\"C\"}]}",
                         strlen("{\"set\":[{\"id\":\"climate1\",\"type\":\"climate\",\"label\":"
                                "\"Living\",\"entity\":\"climate.living\",\"current_value\":22.5,"
                                "\"current_unit\":\"C\",\"target_value\":23,\"unit\":\"C\"}]}"),
                         err, sizeof(err)),
                     ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 2);
        CHECK_EQ_INT(cyd_model_struct_gen(), 2);
        CHECK_EQ_INT(cyd_model_row_count(), 4);
        cyd_row_t row;
        CHECK(cyd_model_find_row("climate1", &row));
        CHECK_EQ_INT(row.climate.target_value_m, 23000);
        CHECK_EQ_INT(row.climate.current_value_m, 22500);
        CHECK_EQ_INT(row.min_m, 5000); // defaults re-applied by the row parser, not the old row
        CHECK(cyd_model_find_row("multi1", &row)); // neighbours untouched

        // A new id appends at the end.
        const char *append =
            "{\"set\":[{\"id\":\"lights\",\"type\":\"status\",\"label\":\"Lights\",\"value\":\"3 on\"}]}";
        CHECK_EQ_INT(cyd_model_edit_json(append, strlen(append), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 3);
        CHECK_EQ_INT(cyd_model_row_count(), 5);
        {
            cyd_screen_t screen;
            cyd_model_snapshot(&screen);
            CHECK_STR(screen.rows[4].id, "lights");
            CHECK_STR(screen.rows[4].value, "3 on");
        }

        // delete removes an id and closes the gap; a second delete of the same id is refused.
        const char *drop = "{\"delete\":[\"multi1\"]}";
        CHECK_EQ_INT(cyd_model_edit_json(drop, strlen(drop), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 4);
        CHECK_EQ_INT(cyd_model_row_count(), 4);
        CHECK(!cyd_model_find_row("multi1", &row));
        CHECK_EQ_INT(cyd_model_edit_json(drop, strlen(drop), err, sizeof(err)), ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "unknown row id");
        CHECK_EQ_INT(cyd_model_rev(), 4); // a rejected edit changes nothing

        // title and theme alone; then a set that reproduces the current row is a no-op.
        const char *retheme = "{\"title\":\"Den\",\"theme\":\"contrast\"}";
        CHECK_EQ_INT(cyd_model_edit_json(retheme, strlen(retheme), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 5);
        {
            cyd_screen_t screen;
            cyd_model_snapshot(&screen);
            CHECK_STR(screen.title, "Den");
            CHECK_EQ_INT(screen.theme, CYD_THEME_CONTRAST);
        }
        const char *same_title = "{\"title\":\"Den\",\"theme\":\"contrast\"}";
        CHECK_EQ_INT(cyd_model_edit_json(same_title, strlen(same_title), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 5); // nothing changed: no rev bump, no redraw
        CHECK_EQ_INT(cyd_model_struct_gen(), 5);

        // clear empties the rows whatever the member order, then set fills them again.
        const char *reset =
            "{\"set\":[{\"id\":\"only\",\"type\":\"status\",\"label\":\"Only\",\"value\":\"1\"}],"
            "\"clear\":true}";
        CHECK_EQ_INT(cyd_model_edit_json(reset, strlen(reset), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_row_count(), 1);
        CHECK_EQ_INT(cyd_model_rev(), 6);
        CHECK(cyd_model_find_row("only", &row));

        // Persistence: the document screen_get (and persist_screen) writes re-parses to the same
        // screen, so an edit survives a reboot once it is written to SPIFFS.
        {
            char json[2048];
            CHECK(cyd_model_to_json(json, sizeof(json)));
            cyd_screen_t reparsed;
            CHECK_EQ_INT(parse(json, &reparsed, err, sizeof(err)), ESP_OK);
            cyd_screen_t current;
            cyd_model_snapshot(&current);
            CHECK(cyd_model_screen_equal(&current, &reparsed));
        }
    }

    // screen_edit limits and rejections: the live screen is never part-changed.
    {
        cyd_model_init();
        CHECK_EQ_INT(cyd_model_set_json(NEW_ROWS, strlen(NEW_ROWS), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 1);

        // A divider is appended and given the private id of its position (as in screen_set).
        const char *empty_row = "{\"set\":[{}],\"clear\":false}";
        CHECK_EQ_INT(cyd_model_edit_json(empty_row, strlen(empty_row), err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "row is empty");

        const char *dividers =
            "{\"set\":[{\"id\":\"d\",\"type\":\"divider\"},"
            "{\"type\":\"divider\"}]}";
        CHECK_EQ_INT(cyd_model_edit_json(dividers, strlen(dividers), err, sizeof(err)), ESP_OK);
        cyd_row_t row;
        CHECK(cyd_model_find_row("d", &row));
        CHECK(cyd_model_find_row("divider-5", &row)); // the unnamed divider took its position's id
        CHECK_EQ_INT(cyd_model_row_count(), 6);

        // Filling past 8 rows is refused, and the ninth row never lands.
        cyd_model_init();
        CHECK_EQ_INT(cyd_model_set_json(NEW_ROWS, strlen(NEW_ROWS), err, sizeof(err)), ESP_OK);
        const char *fill =
            "{\"set\":[{\"id\":\"a\",\"type\":\"status\",\"label\":\"A\",\"value\":\"1\"},"
            "{\"id\":\"b\",\"type\":\"status\",\"label\":\"B\",\"value\":\"2\"},"
            "{\"id\":\"c\",\"type\":\"status\",\"label\":\"C\",\"value\":\"3\"},"
            "{\"id\":\"d\",\"type\":\"status\",\"label\":\"D\",\"value\":\"4\"}]}";
        CHECK_EQ_INT(cyd_model_edit_json(fill, strlen(fill), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_row_count(), 8);
        const uint32_t full_rev = cyd_model_rev();
        const char *ninth =
            "{\"set\":[{\"id\":\"z9\",\"type\":\"status\",\"label\":\"Z\",\"value\":\"9\"}]}";
        CHECK_EQ_INT(cyd_model_edit_json(ninth, strlen(ninth), err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "at most 8 rows");
        CHECK_EQ_INT(cyd_model_row_count(), 8);
        CHECK_EQ_INT(cyd_model_rev(), full_rev);
        CHECK(!cyd_model_find_row("z9", &row));
        // Replacing an existing row still works on a full screen.
        const char *replace_full =
            "{\"set\":[{\"id\":\"a\",\"type\":\"status\",\"label\":\"A2\",\"value\":\"10\"}]}";
        CHECK_EQ_INT(cyd_model_edit_json(replace_full, strlen(replace_full), err, sizeof(err)),
                     ESP_OK);
        CHECK_EQ_INT(cyd_model_row_count(), 8);
        CHECK(cyd_model_find_row("a", &row));
        CHECK_STR(row.label, "A2");

        // Over-long and malformed edits.
        CHECK_EQ_INT(cyd_model_edit_json("{}", 2, err, sizeof(err)), ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "edit is empty");
        CHECK_EQ_INT(cyd_model_edit_json("[]", 2, err, sizeof(err)), ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "must be a JSON object");
        CHECK_EQ_INT(cyd_model_edit_json("{\"colours\":1}", strlen("{\"colours\":1}"), err,
                                         sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "unknown field");
        CHECK_EQ_INT(cyd_model_edit_json("{\"clear\":1}", strlen("{\"clear\":1}"), err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "clear must be true or false");
        CHECK_EQ_INT(cyd_model_edit_json("{\"theme\":\"neon\"}", strlen("{\"theme\":\"neon\"}"), err,
                                         sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "unknown theme");
        CHECK_EQ_INT(cyd_model_edit_json("{\"set\":[{\"id\":\"x\"}]}", strlen("{\"set\":[{\"id\":\"x\"}]}"),
                                         err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "missing type");
        {
            // clear:true empties the rows, so the screen can be rebuilt without re-sending it.
            const char *clear_all = "{\"clear\":true}";
            CHECK_EQ_INT(cyd_model_edit_json(clear_all, strlen(clear_all), err, sizeof(err)), ESP_OK);
            CHECK_EQ_INT(cyd_model_row_count(), 0);
            // Duplicate ids inside one set array are refused rather than silently last-wins.
            const char *dup =
                "{\"set\":[{\"id\":\"q\",\"type\":\"status\",\"label\":\"Q\",\"value\":\"1\"},"
                "{\"id\":\"q\",\"type\":\"status\",\"label\":\"R\",\"value\":\"2\"}]}";
            CHECK_EQ_INT(cyd_model_edit_json(dup, strlen(dup), err, sizeof(err)),
                         ESP_ERR_INVALID_ARG);
            CHECK_CONTAINS(err, "duplicate row id");
            CHECK_EQ_INT(cyd_model_row_count(), 0); // rejected: the first q was discarded too
        }
        {
            const char *bad_delete = "{\"delete\":[\"Bad Id\"]}";
            CHECK_EQ_INT(cyd_model_edit_json(bad_delete, strlen(bad_delete), err, sizeof(err)),
                         ESP_ERR_INVALID_ARG);
            CHECK_CONTAINS(err, "lowercase");
            const char *many = "{\"delete\":[]}";
            CHECK_EQ_INT(cyd_model_edit_json(many, strlen(many), err, sizeof(err)), ESP_OK);
        }
        {
            // A delete and a set of the same id in one edit: the delete runs first, so the set
            // appends it again instead of replacing.
            cyd_model_init();
            CHECK_EQ_INT(cyd_model_set_json(NEW_ROWS, strlen(NEW_ROWS), err, sizeof(err)), ESP_OK);
            const char *swap =
                "{\"delete\":[\"msg1\"],\"set\":[{\"id\":\"msg1\",\"type\":\"message\","
                "\"sender\":\"Cyd\",\"text\":\"hi\"}]}";
            CHECK_EQ_INT(cyd_model_edit_json(swap, strlen(swap), err, sizeof(err)), ESP_OK);
            CHECK_EQ_INT(cyd_model_row_count(), 4);
            cyd_screen_t screen;
            cyd_model_snapshot(&screen);
            CHECK_STR(screen.rows[3].id, "msg1");
            CHECK_STR(screen.rows[3].message.text, "hi");
        }
    }

    // --- message timestamps (device-owned, SNTP-stamped) ----------------------------------------
    {
        char doc[512];
        char json[512];
        cyd_screen_t screen;
        cyd_row_t row;
        const uint32_t t0 = 1798295400u;
        const uint32_t t1 = t0 + 30;

        // A new message is stamped from the synced wall clock and written as `ts`.
        stub_set_epoch(t0);
        cyd_model_init();
        snprintf(doc, sizeof(doc),
                 "{\"rows\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\","
                 "\"text\":\"hi\"}]}");
        CHECK_EQ_INT(cyd_model_set_json(doc, strlen(doc), err, sizeof(err)), ESP_OK);
        CHECK(cyd_model_find_row("m", &row));
        CHECK_EQ_INT(row.message.ts, t0);
        CHECK(cyd_model_to_json(json, sizeof(json)));
        CHECK_CONTAINS(json, "\"ts\":1798295400");
        CHECK_EQ_INT(parse(json, &screen, err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(screen.rows[0].message.ts, t0);

        // Re-posting the same document (no ts) or the screen_get round trip is a no-op: no rev bump
        // and the device timestamp is preserved.
        CHECK_EQ_INT(cyd_model_set_json(doc, strlen(doc), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 1);
        CHECK_EQ_INT(cyd_model_set_json(json, strlen(json), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 1);

        // Same content at a later clock value stays unchanged, including through screen_edit.
        stub_set_epoch(t1);
        const char *same_edit =
            "{\"set\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\",\"text\":\"hi\"}]}";
        CHECK_EQ_INT(cyd_model_edit_json(same_edit, strlen(same_edit), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 1);
        CHECK(cyd_model_find_row("m", &row));
        CHECK_EQ_INT(row.message.ts, t0);

        // Changed text is a new message: re-stamped with the new clock.
        const char *changed =
            "{\"set\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\",\"text\":\"bye\"}]}";
        CHECK_EQ_INT(cyd_model_edit_json(changed, strlen(changed), err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(cyd_model_rev(), 2);
        CHECK(cyd_model_find_row("m", &row));
        CHECK_EQ_INT(row.message.ts, t1);

        // row_update changes the displayed text, so it re-stamps too.
        stub_set_epoch(t1 + 60);
        cyd_row_patch_t patch = {0};
        patch.has_value = true;
        snprintf(patch.value, sizeof(patch.value), "latest");
        CHECK(cyd_model_patch_row("m", &patch, err, sizeof(err)));
        CHECK(cyd_model_find_row("m", &row));
        CHECK_EQ_INT(row.message.ts, t1 + 60);
        CHECK_STR(row.message.text, "latest");
        CHECK_STR(row.value, "");  // value stays a patch alias, not a second copy
        CHECK(cyd_model_to_json(json, sizeof(json)));
        CHECK_CONTAINS(json, "\"text\":\"latest\"");
        CHECK_CONTAINS(json, "\"ts\":1798295490");

        // No synced clock (offline boot restore): a cached ts survives, a new row stays 0.
        stub_set_epoch(0);
        cyd_model_init();
        snprintf(doc, sizeof(doc),
                 "{\"rows\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\","
                 "\"text\":\"hi\",\"ts\":1650000000}]}");
        CHECK_EQ_INT(cyd_model_set_json(doc, strlen(doc), err, sizeof(err)), ESP_OK);
        CHECK(cyd_model_find_row("m", &row));
        CHECK_EQ_INT(row.message.ts, 1650000000);
        cyd_model_init();
        snprintf(doc, sizeof(doc),
                 "{\"rows\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\","
                 "\"text\":\"hi\"}]}");
        CHECK_EQ_INT(cyd_model_set_json(doc, strlen(doc), err, sizeof(err)), ESP_OK);
        CHECK(cyd_model_find_row("m", &row));
        CHECK_EQ_INT(row.message.ts, 0);

        // ts is message-only and must be a non-negative 32-bit integer.
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\","
                           "\"text\":\"hi\",\"ts\":-1}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "ts must be");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\","
                           "\"text\":\"hi\",\"ts\":4294967296}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "ts must be");
        CHECK_EQ_INT(parse("{\"rows\":[{\"id\":\"s\",\"type\":\"status\",\"label\":\"L\","
                           "\"value\":\"v\",\"ts\":1}]}",
                           &screen, err, sizeof(err)),
                     ESP_ERR_INVALID_ARG);

        // An agent-supplied ts on a synced device is not authoritative: a new message is stamped
        // with the device clock instead of trusting the document.
        stub_set_epoch(t0);
        cyd_model_init();
        snprintf(doc, sizeof(doc),
                 "{\"rows\":[{\"id\":\"m\",\"type\":\"message\",\"sender\":\"a\","
                 "\"text\":\"hi\",\"ts\":1650000000}]}");
        CHECK_EQ_INT(cyd_model_set_json(doc, strlen(doc), err, sizeof(err)), ESP_OK);
        CHECK(cyd_model_find_row("m", &row));
        CHECK_EQ_INT(row.message.ts, t0);

        // cyd_model_set (compiled screens) never invents a timestamp.
        cyd_model_init();
        cyd_screen_t compiled;
        memset(&compiled, 0, sizeof(compiled));
        compiled.row_count = 1;
        compiled.rows[0].type = CYD_ROW_MESSAGE;
        snprintf(compiled.rows[0].id, sizeof(compiled.rows[0].id), "m");
        snprintf(compiled.rows[0].message.sender, sizeof(compiled.rows[0].message.sender), "a");
        snprintf(compiled.rows[0].message.text, sizeof(compiled.rows[0].message.text), "hi");
        cyd_model_set(&compiled);
        CHECK(cyd_model_find_row("m", &row));
        CHECK_EQ_INT(row.message.ts, 0);
        stub_set_epoch(0);
    }

    TEST_SUMMARY();
}
