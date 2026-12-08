// entity.c: the domain whitelist, the sheet's action -> fixed-service table, the live-state tone
// rules and the service-data bodies. These are what an `entity` row can actually do, so they are
// proven on the host rather than discovered with a finger on the glass.
#include <stdio.h>
#include <string.h>

#include "entity.h"
#include "model.h"
#include "test.h"

static cyd_row_t make_row(const char *entity, int options) {
    cyd_row_t row;
    memset(&row, 0, sizeof(row));
    row.type = CYD_ROW_ENTITY;
    snprintf(row.id, sizeof(row.id), "r");
    snprintf(row.label, sizeof(row.label), "R");
    snprintf(row.entity, sizeof(row.entity), "%s", entity);
    row.step_m = 1000;
    row.min_m = 0;
    row.max_m = 100000;
    row.item_count = (uint8_t)options;
    return row;
}

static void check_domains(void) {
    static const char *const allowed[] = {"light",   "switch",       "fan",          "cover",
                                          "lock",    "media_player", "vacuum",       "scene",
                                          "select",  "input_select", "number",       "input_number"};
    for (size_t i = 0; i < sizeof(allowed) / sizeof(allowed[0]); i++) {
        CHECK(cyd_entity_domain_allowed(allowed[i]));
    }
    CHECK(!cyd_entity_domain_allowed("climate"));
    CHECK(!cyd_entity_domain_allowed("sensor"));
    CHECK(!cyd_entity_domain_allowed(""));
    CHECK(!cyd_entity_domain_allowed(NULL));

    char domain[24];
    CHECK(cyd_entity_domain_of("light.kitchen", domain, sizeof(domain)));
    CHECK_STR(domain, "light");
    CHECK(cyd_entity_domain_of("input_number.volume", domain, sizeof(domain)));
    CHECK_STR(domain, "input_number");
    CHECK(!cyd_entity_domain_of("nodot", domain, sizeof(domain)));
    CHECK(!cyd_entity_domain_of(".leading", domain, sizeof(domain)));
    CHECK(!cyd_entity_domain_of("light.", domain, sizeof(domain)));  // empty object id is invalid
    CHECK(!cyd_entity_domain_of("light.kitchen", domain, 5));        // prefix does not fit
}

static void check_actions(void) {
    cyd_entity_action_t actions[CYD_ENTITY_OPTIONS_MAX];

    cyd_row_t row = make_row("light.desk", 0);
    CHECK_EQ_INT(cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX), 2);
    CHECK_EQ_INT(actions[0].op, CYD_ENTITY_OP_ON);
    CHECK_STR(actions[0].domain, "homeassistant");
    CHECK_STR(actions[0].service, "turn_on");
    CHECK_EQ_INT(actions[1].op, CYD_ENTITY_OP_OFF);
    CHECK_STR(actions[1].service, "turn_off");

    row = make_row("cover.blind", 0);
    CHECK_EQ_INT(cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX), 3);
    CHECK_STR(actions[0].service, "open_cover");
    CHECK_STR(actions[1].service, "stop_cover");
    CHECK_STR(actions[2].service, "close_cover");
    CHECK_STR(actions[0].domain, "cover");

    row = make_row("lock.front", 0);
    CHECK_EQ_INT(cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX), 2);
    CHECK_STR(actions[0].service, "lock");
    CHECK_STR(actions[1].service, "unlock");

    row = make_row("media_player.tv", 0);
    CHECK_EQ_INT(cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX), 3);
    CHECK_STR(actions[0].service, "media_play_pause");
    CHECK_STR(actions[1].service, "next_track");
    CHECK_STR(actions[2].service, "previous_track");

    row = make_row("vacuum.robo", 0);
    CHECK_EQ_INT(cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX), 3);
    CHECK_STR(actions[0].service, "start");
    CHECK_STR(actions[1].service, "pause");
    CHECK_STR(actions[2].service, "return_to_base");

    row = make_row("scene.night", 0);
    CHECK_EQ_INT(cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX), 1);
    CHECK_STR(actions[0].service, "turn_on");
    CHECK_STR(actions[0].domain, "scene");

    // A select offers one button per option, labelled with the option text and carrying its index.
    row = make_row("input_select.mode", 3);
    snprintf(row.entity_options[0].label, CYD_OPTION_LEN, "Work");
    snprintf(row.entity_options[1].label, CYD_OPTION_LEN, "Focus");
    snprintf(row.entity_options[2].label, CYD_OPTION_LEN, "Off");
    CHECK_EQ_INT(cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX), 3);
    CHECK_EQ_INT(actions[2].op, CYD_ENTITY_OP_SELECT);
    CHECK_STR(actions[2].label, "Off");
    CHECK_EQ_INT(actions[2].option, 2);
    CHECK_STR(actions[2].domain, "input_select");
    CHECK_STR(actions[2].service, "select_option");

    // Number rows expose STEP_DOWN then STEP_UP, both number.set_value.
    row = make_row("number.volume", 0);
    CHECK(cyd_entity_is_number(&row));
    CHECK_EQ_INT(cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX), 2);
    CHECK_EQ_INT(actions[0].op, CYD_ENTITY_OP_STEP_DOWN);
    CHECK_EQ_INT(actions[1].op, CYD_ENTITY_OP_STEP_UP);
    CHECK_STR(actions[0].domain, "number");
    CHECK_STR(actions[0].service, "set_value");
    cyd_row_t toggle_row = make_row("light.x", 0);
    CHECK(!cyd_entity_is_number(&toggle_row));

    // An unsupported domain offers nothing, and the cap is respected.
    row = make_row("sensor.x", 0);
    CHECK_EQ_INT(cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX), 0);
    row = make_row("cover.x", 0);
    CHECK_EQ_INT(cyd_entity_actions(&row, actions, 1), 1);
}

static void check_tone(void) {
    CHECK_EQ_INT(cyd_entity_state_tone("on"), CYD_TONE_OK);
    CHECK_EQ_INT(cyd_entity_state_tone("open"), CYD_TONE_OK);
    CHECK_EQ_INT(cyd_entity_state_tone("unlocked"), CYD_TONE_OK);
    CHECK_EQ_INT(cyd_entity_state_tone("playing"), CYD_TONE_OK);
    CHECK_EQ_INT(cyd_entity_state_tone("cleaning"), CYD_TONE_OK);
    CHECK_EQ_INT(cyd_entity_state_tone("off"), CYD_TONE_MUTED);
    CHECK_EQ_INT(cyd_entity_state_tone("closed"), CYD_TONE_MUTED);
    CHECK_EQ_INT(cyd_entity_state_tone("locked"), CYD_TONE_MUTED);
    CHECK_EQ_INT(cyd_entity_state_tone("docked"), CYD_TONE_MUTED);
    CHECK_EQ_INT(cyd_entity_state_tone("unavailable"), CYD_TONE_ERR);
    CHECK_EQ_INT(cyd_entity_state_tone("unknown"), CYD_TONE_ERR);
    CHECK_EQ_INT(cyd_entity_state_tone("18.5"), CYD_TONE_DEFAULT);
    CHECK_EQ_INT(cyd_entity_state_tone(""), CYD_TONE_DEFAULT);
    CHECK_EQ_INT(cyd_entity_state_tone(NULL), CYD_TONE_DEFAULT);
}

static void check_state_text(void) {
    char text[48];
    // A scene's state is a last-activated timestamp; it reads as Ready, not a raw time.
    cyd_entity_state_text("scene.office_work", "2026-12-07T19:24:24.914084+00:00", text,
                          sizeof(text));
    CHECK_STR(text, "Ready");
    cyd_entity_state_text("scene.x", "unavailable", text, sizeof(text));
    CHECK_STR(text, "unavailable");
    cyd_entity_state_text("light.desk", "on", text, sizeof(text));
    CHECK_STR(text, "on");
    cyd_entity_state_text("number.vol", "42", text, sizeof(text));
    CHECK_STR(text, "42");
    cyd_entity_state_text("light.desk", "", text, sizeof(text));
    CHECK_STR(text, "-");
    cyd_entity_state_text("light.desk", NULL, text, sizeof(text));
    CHECK_STR(text, "-");
}

static void check_numbers(void) {
    int32_t milli = 0;
    CHECK(cyd_entity_parse_number("21.5", &milli));
    CHECK_EQ_INT(milli, 21500);
    CHECK(cyd_entity_parse_number("-3", &milli));
    CHECK_EQ_INT(milli, -3000);
    CHECK(!cyd_entity_parse_number("unavailable", &milli));
    CHECK(!cyd_entity_parse_number("21.5x", &milli));
    CHECK(!cyd_entity_parse_number("", &milli));

    cyd_row_t row = make_row("number.volume", 0);
    row.min_m = 0;
    row.max_m = 100000;
    row.step_m = 5000;
    CHECK_EQ_INT(cyd_entity_step_milli(&row, +1, 40000), 45000);
    CHECK_EQ_INT(cyd_entity_step_milli(&row, -1, 0), 0);          // clamped at min
    CHECK_EQ_INT(cyd_entity_step_milli(&row, +1, 98000), 100000);  // clamped at max
    // A raw HA value between steps steps once then snaps to the grid anchored at min.
    CHECK_EQ_INT(cyd_entity_step_milli(&row, +1, 42000), 45000);
}

static void check_body(void) {
    char body[64];
    cyd_entity_action_t actions[CYD_ENTITY_OPTIONS_MAX];

    cyd_row_t row = make_row("light.desk", 0);
    cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX);
    CHECK(cyd_entity_action_body(&row, &actions[0], 0, body, sizeof(body)));
    CHECK_STR(body, "{}");  // the service takes the entity alone

    row = make_row("number.volume", 0);
    cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX);
    CHECK(cyd_entity_action_body(&row, &actions[1], 42500, body, sizeof(body)));
    CHECK_STR(body, "{\"value\":42.5}");
    CHECK(cyd_entity_action_body(&row, &actions[0], 1000, body, sizeof(body)));
    CHECK_STR(body, "{\"value\":1}");

    row = make_row("select.mode", 2);
    snprintf(row.entity_options[0].label, CYD_OPTION_LEN, "Work");
    snprintf(row.entity_options[1].label, CYD_OPTION_LEN, "Movie night");
    cyd_entity_actions(&row, actions, CYD_ENTITY_OPTIONS_MAX);
    CHECK(cyd_entity_action_body(&row, &actions[1], 0, body, sizeof(body)));
    CHECK_STR(body, "{\"option\":\"Movie night\"}");
    // An out-of-range option or a JSON-breaking label is refused rather than emitted.
    CHECK(!cyd_entity_action_body(&row, &actions[1], 0, body, 8));
    snprintf(row.entity_options[1].label, CYD_OPTION_LEN, "bad\"option");
    CHECK(!cyd_entity_action_body(&row, &actions[1], 0, body, sizeof(body)));
}

int main(void) {
    check_domains();
    check_actions();
    check_tone();
    check_state_text();
    check_numbers();
    check_body();
    TEST_SUMMARY();
}
