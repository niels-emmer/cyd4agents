// Action rows: the `ha_event` kind (tap fires a Home Assistant event) parses, validates its event
// name charset, round-trips through the writer, and rejects HA-service fields it does not own.
#include <stdio.h>
#include <string.h>

#include "json.h"
#include "model.h"
#include "test.h"

static bool parse(const char *doc, cyd_screen_t *screen, char *err, size_t err_cap) {
    return cyd_model_parse_json(doc, strlen(doc), screen, err, err_cap) == ESP_OK;
}

int main(void) {
    char err[128] = "";
    cyd_screen_t screen;

    // A valid ha_event action round-trips (kind + event + data).
    static const char *const doc =
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Start build\","
        "\"action\":{\"kind\":\"ha_event\",\"event\":\"cyd_trigger\",\"data\":\"start_build\"}}]}";
    CHECK(parse(doc, &screen, err, sizeof(err)));
    CHECK_EQ_INT(screen.rows[0].action.kind, CYD_ACTION_HA_EVENT);
    CHECK_STR(screen.rows[0].action.event, "cyd_trigger");
    CHECK_STR(screen.rows[0].action.data, "start_build");
    char out[512];
    screen.rev = 3;
    CHECK(cyd_model_write_json(&screen, out, sizeof(out)));
    CHECK_CONTAINS(out, "\"kind\":\"ha_event\"");
    CHECK_CONTAINS(out, "\"event\":\"cyd_trigger\"");
    CHECK_CONTAINS(out, "\"data\":\"start_build\"");
    cyd_screen_t back;
    CHECK(parse(out, &back, err, sizeof(err)));
    CHECK_EQ_INT(back.rows[0].action.kind, CYD_ACTION_HA_EVENT);
    CHECK_STR(back.rows[0].action.event, "cyd_trigger");

    // Data is optional.
    static const char *const no_data =
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Go\","
        "\"action\":{\"kind\":\"ha_event\",\"event\":\"cyd_trigger\"}}]}";
    CHECK(parse(no_data, &screen, err, sizeof(err)));
    CHECK_EQ_INT(screen.rows[0].action.kind, CYD_ACTION_HA_EVENT);
    CHECK_STR(screen.rows[0].action.data, "");

    // Validation: event name is required and must be [a-z0-9_]+; HA-service fields are refused.
    static const char *const bad[] = {
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Go\","
        "\"action\":{\"kind\":\"ha_event\"}}]}",
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Go\","
        "\"action\":{\"kind\":\"ha_event\",\"event\":\"Bad-Name\"}}]}",
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Go\","
        "\"action\":{\"kind\":\"ha_event\",\"event\":\"cyd/../x\"}}]}",
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Go\","
        "\"action\":{\"kind\":\"ha_event\",\"event\":\"ev\",\"entity\":\"light.x\"}}]}",
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Go\","
        "\"action\":{\"kind\":\"ha_event\",\"event\":\"ev\",\"service\":\"turn_on\"}}]}",
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Go\","
        "\"action\":{\"kind\":\"ha_event\",\"event\":\"ev\",\"domain\":\"light\"}}]}",
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Go\","
        "\"action\":{\"kind\":\"ha_event\",\"event\":\"0123456789012345678901234\"}}]}",
        // An object payload would be silently dropped by ha_event (its data is a string); reject it.
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Go\","
        "\"action\":{\"kind\":\"ha_event\",\"event\":\"ev\",\"data\":{\"x\":1}}}]}",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(!parse(bad[i], &screen, err, sizeof(err)));
    }

    // The existing kinds are unchanged.
    static const char *const none_doc =
        "{\"rows\":[{\"id\":\"go\",\"type\":\"action\",\"label\":\"Go\","
        "\"action\":{\"kind\":\"event\",\"event\":\"reply\"}}]}";
    CHECK(parse(none_doc, &screen, err, sizeof(err)));
    CHECK_EQ_INT(screen.rows[0].action.kind, CYD_ACTION_EVENT);

    TEST_SUMMARY();
}
