// Clock row: parse/validate/write, showDate default (true) and round-trip, label optional, other
// fields rejected, and showDate as document content for screen equality.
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

    // Minimal clock row: label optional, showDate defaults to true.
    static const char *const doc = "{\"rows\":[{\"id\":\"clock\",\"type\":\"clock\"}]}";
    CHECK(parse(doc, &screen, err, sizeof(err)));
    CHECK_EQ_INT(screen.rows[0].type, CYD_ROW_CLOCK);
    CHECK(screen.rows[0].clock.show_date);
    CHECK_STR(screen.rows[0].label, "");

    // showDate false round-trips; label is optional but kept.
    static const char *const no_date =
        "{\"rows\":[{\"id\":\"c\",\"type\":\"clock\",\"label\":\"Local\",\"showDate\":false}]}";
    CHECK(parse(no_date, &screen, err, sizeof(err)));
    CHECK(!screen.rows[0].clock.show_date);
    CHECK_STR(screen.rows[0].label, "Local");
    char out[512];
    screen.rev = 2;
    CHECK(cyd_model_write_json(&screen, out, sizeof(out)));
    CHECK_CONTAINS(out, "\"type\":\"clock\"");
    CHECK_CONTAINS(out, "\"showDate\":false");
    cyd_screen_t back;
    CHECK(parse(out, &back, err, sizeof(err)));
    CHECK(!back.rows[0].clock.show_date);
    static const char *const with_date =
        "{\"rows\":[{\"id\":\"c\",\"type\":\"clock\",\"showDate\":true}]}";
    CHECK(parse(with_date, &screen, err, sizeof(err)));
    screen.rev = 1;
    CHECK(cyd_model_write_json(&screen, out, sizeof(out)));
    CHECK_CONTAINS(out, "\"showDate\":true");

    // row_update accepts label only on a clock row (value/tone would mutate fields the row never
    // renders or persists).
    {
        cyd_model_init();
        char merr[64] = "";
        CHECK_EQ_INT(cyd_model_set_json(doc, strlen(doc), merr, sizeof(merr)), ESP_OK);
        cyd_row_patch_t label_patch = {.has_label = true};
        snprintf(label_patch.label, sizeof(label_patch.label), "Wall");
        CHECK(cyd_model_patch_row("clock", &label_patch, merr, sizeof(merr)));
        cyd_row_patch_t value_patch = {.has_value = true};
        snprintf(value_patch.value, sizeof(value_patch.value), "12:00");
        merr[0] = '\0';
        CHECK(!cyd_model_patch_row("clock", &value_patch, merr, sizeof(merr)));
        CHECK_CONTAINS(merr, "label only");
        cyd_row_patch_t tone_patch = {.has_tone = true, .tone = CYD_TONE_OK};
        CHECK(!cyd_model_patch_row("clock", &tone_patch, merr, sizeof(merr)));
        cyd_row_patch_t on_patch = {.has_on = true, .on = true};
        CHECK(!cyd_model_patch_row("clock", &on_patch, merr, sizeof(merr)));
        cyd_row_t row;
        CHECK(cyd_model_find_row("clock", &row));
        CHECK_STR(row.label, "Wall");
    }

    // showDate is document content: changing it makes two screens unequal (a real screen_set).
    cyd_screen_t a;
    cyd_screen_t b;
    CHECK(parse(with_date, &a, err, sizeof(err)));
    CHECK(parse(no_date, &b, err, sizeof(err)));
    CHECK(!cyd_model_screen_equal(&a, &b));
    CHECK(cyd_model_screen_equal(&a, &a));

    // Validation: only label and showDate; wrong types and other row fields are rejected.
    static const char *const bad[] = {
        "{\"rows\":[{\"id\":\"c\",\"type\":\"clock\",\"showDate\":\"yes\"}]}",
        "{\"rows\":[{\"id\":\"c\",\"type\":\"clock\",\"value\":\"12:00\"}]}",
        "{\"rows\":[{\"id\":\"c\",\"type\":\"clock\",\"seconds\":30}]}",
        "{\"rows\":[{\"id\":\"c\",\"type\":\"clock\",\"entity\":\"light.a\"}]}",
        "{\"rows\":[{\"id\":\"c\",\"type\":\"clock\",\"tone\":\"ok\"}]}",
        "{\"rows\":[{\"id\":\"c\",\"type\":\"clock\",\"on\":true}]}",
        "{\"rows\":[{\"id\":\"c\",\"type\":\"status\",\"label\":\"S\",\"value\":\"1\",\"showDate\":true}]}",
        "{\"rows\":[{\"id\":\"c\",\"type\":\"timer\",\"label\":\"T\",\"seconds\":5,\"showDate\":true}]}",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(!parse(bad[i], &screen, err, sizeof(err)));
    }

    TEST_SUMMARY();
}
