// Timer row: parser/validator/writer, the RAM-only Start/Pause/Reset/completion state machine, and
// the rule that runtime state is not part of a screen document (a re-post during a run is a no-op).
#include <stdio.h>
#include <string.h>

#include "json.h"
#include "model.h"
#include "test.h"

static const char *const DOC =
    "{\"rows\":[{\"id\":\"tea\",\"type\":\"timer\",\"label\":\"Tea\",\"seconds\":240},"
    "{\"id\":\"egg\",\"type\":\"timer\",\"label\":\"Egg\",\"seconds\":180}]}";

int main(void) {
    char err[128] = "";
    cyd_screen_t screen;
    CHECK_EQ_INT(cyd_model_parse_json(DOC, strlen(DOC), &screen, err, sizeof(err)), ESP_OK);
    CHECK_EQ_INT(screen.row_count, 2);
    CHECK_EQ_INT(screen.rows[0].type, CYD_ROW_TIMER);
    CHECK_EQ_INT(screen.rows[0].timer.seconds, 240);
    CHECK_EQ_INT(screen.rows[0].timer.state, CYD_TIMER_IDLE);
    CHECK_EQ_INT(screen.rows[0].timer.remaining_ms, 240000);
    CHECK_EQ_INT(screen.rows[1].timer.seconds, 180);

    // The writer emits the document fields (seconds) and never the runtime state.
    char out[1024];
    screen.rev = 5;
    CHECK(cyd_model_write_json(&screen, out, sizeof(out)));
    CHECK_CONTAINS(out, "\"type\":\"timer\"");
    CHECK_CONTAINS(out, "\"seconds\":240");
    CHECK_NOT_CONTAINS(out, "state");
    CHECK_NOT_CONTAINS(out, "deadline");
    cyd_screen_t back;
    CHECK_EQ_INT(cyd_model_parse_json(out, strlen(out), &back, err, sizeof(err)), ESP_OK);
    CHECK_EQ_INT(back.rows[0].timer.seconds, 240);
    CHECK_EQ_INT(back.rows[1].timer.seconds, 180);

    // Validation: seconds is required and bounded; other row fields are rejected on a timer row and
    // seconds is rejected on every other row type.
    static const char *const bad[] = {
        "{\"rows\":[{\"id\":\"t\",\"type\":\"timer\",\"label\":\"T\"}]}",
        "{\"rows\":[{\"id\":\"t\",\"type\":\"timer\",\"label\":\"T\",\"seconds\":0}]}",
        "{\"rows\":[{\"id\":\"t\",\"type\":\"timer\",\"label\":\"T\",\"seconds\":86401}]}",
        "{\"rows\":[{\"id\":\"t\",\"type\":\"timer\",\"label\":\"T\",\"seconds\":1.5}]}",
        "{\"rows\":[{\"id\":\"t\",\"type\":\"timer\",\"label\":\"T\",\"seconds\":30,\"entity\":\"light.a\"}]}",
        "{\"rows\":[{\"id\":\"t\",\"type\":\"timer\",\"label\":\"T\",\"seconds\":30,\"value\":\"x\"}]}",
        "{\"rows\":[{\"id\":\"t\",\"type\":\"timer\",\"label\":\"T\",\"seconds\":30,\"on\":true}]}",
        "{\"rows\":[{\"id\":\"t\",\"type\":\"timer\",\"label\":\"T\",\"seconds\":30,\"tone\":\"ok\"}]}",
        "{\"rows\":[{\"id\":\"t\",\"type\":\"status\",\"label\":\"T\",\"value\":\"1\",\"seconds\":30}]}",
        "{\"rows\":[{\"id\":\"t\",\"type\":\"message\",\"sender\":\"a\",\"text\":\"b\",\"seconds\":30}]}",
    };
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        CHECK(cyd_model_parse_json(bad[i], strlen(bad[i]), &screen, err, sizeof(err)) != ESP_OK);
    }

    // The state machine, driven through the model (deterministic monotonic ms values).
    cyd_model_init();
    CHECK_EQ_INT(cyd_model_set_json(DOC, strlen(DOC), err, sizeof(err)), ESP_OK);
    const uint32_t rev0 = cyd_model_rev();
    cyd_row_t row;

    // idle -> running: deadline = now + full duration
    CHECK(cyd_model_timer_control("tea", CYD_TIMER_OP_START, 1000, NULL));
    CHECK(cyd_model_find_row("tea", &row));
    CHECK_EQ_INT(row.timer.state, CYD_TIMER_RUNNING);
    CHECK_EQ_INT(row.timer.deadline_ms, 1000 + 240000);
    CHECK(cyd_model_rev() > rev0);
    CHECK_EQ_INT(cyd_model_timer_remaining_ms(&row, 1000), 240000);
    CHECK_EQ_INT(cyd_model_timer_remaining_ms(&row, 61000), 180000);
    CHECK_EQ_INT(cyd_model_timer_remaining_ms(&row, 241000), 0);
    CHECK_EQ_INT(cyd_model_timer_remaining_ms(&row, 300000), 0);

    // starting a running timer is a no-op (no rev bump)
    const uint32_t rev1 = cyd_model_rev();
    CHECK(cyd_model_timer_control("tea", CYD_TIMER_OP_START, 5000, NULL));
    CHECK_EQ_INT(cyd_model_rev(), rev1);

    // pause freezes the remainder; start resumes from it
    CHECK(cyd_model_timer_control("tea", CYD_TIMER_OP_PAUSE, 61000, NULL));
    CHECK(cyd_model_find_row("tea", &row));
    CHECK_EQ_INT(row.timer.state, CYD_TIMER_PAUSED);
    CHECK_EQ_INT(row.timer.remaining_ms, 180000);
    CHECK(cyd_model_timer_control("tea", CYD_TIMER_OP_START, 100000, NULL));
    CHECK(cyd_model_find_row("tea", &row));
    CHECK_EQ_INT(row.timer.deadline_ms, 100000 + 180000);

    // tick: nothing before the deadline, completes at it and only once
    char done[CYD_ID_LEN];
    CHECK(!cyd_model_timer_tick(279999, done, sizeof(done)));
    CHECK(cyd_model_timer_tick(280000, done, sizeof(done)));
    CHECK_STR(done, "tea");
    CHECK(cyd_model_find_row("tea", &row));
    CHECK_EQ_INT(row.timer.state, CYD_TIMER_DONE);
    CHECK_EQ_INT(cyd_model_timer_remaining_ms(&row, 280001), 0);
    CHECK(!cyd_model_timer_tick(280001, done, sizeof(done)));

    // start from done restarts at the full duration
    CHECK(cyd_model_timer_control("tea", CYD_TIMER_OP_START, 300000, NULL));
    CHECK(cyd_model_find_row("tea", &row));
    CHECK_EQ_INT(row.timer.state, CYD_TIMER_RUNNING);
    CHECK_EQ_INT(row.timer.deadline_ms, 300000 + 240000);

    // reset returns to idle at the full duration
    CHECK(cyd_model_timer_control("tea", CYD_TIMER_OP_RESET, 310000, NULL));
    CHECK(cyd_model_find_row("tea", &row));
    CHECK_EQ_INT(row.timer.state, CYD_TIMER_IDLE);
    CHECK_EQ_INT(row.timer.remaining_ms, 240000);
    CHECK_EQ_INT(cyd_model_timer_remaining_ms(&row, 999999), 240000);

    // the other timer is untouched; an unknown id is refused
    CHECK(cyd_model_find_row("egg", &row));
    CHECK_EQ_INT(row.timer.state, CYD_TIMER_IDLE);
    CHECK(!cyd_model_timer_control("nope", CYD_TIMER_OP_START, 400000, NULL));

    // Runtime state is not document content: starting a timer and re-posting the same screen is
    // still a no-op (no rev bump, the running state survives).
    CHECK(cyd_model_timer_control("egg", CYD_TIMER_OP_START, 400000, NULL));
    const uint32_t rev_run = cyd_model_rev();
    CHECK_EQ_INT(cyd_model_set_json(DOC, strlen(DOC), err, sizeof(err)), ESP_OK);
    CHECK_EQ_INT(cyd_model_rev(), rev_run);
    CHECK(cyd_model_find_row("egg", &row));
    CHECK_EQ_INT(row.timer.state, CYD_TIMER_RUNNING);

    // A row_update on a timer row patches the label without corrupting the timer state; value and
    // tone are refused (the parser rejects them and the writer never persists them).
    cyd_row_patch_t patch = {.has_label = true};
    snprintf(patch.label, sizeof(patch.label), "Eggs");
    CHECK(cyd_model_patch_row("egg", &patch, err, sizeof(err)));
    CHECK(cyd_model_find_row("egg", &row));
    CHECK_STR(row.label, "Eggs");
    CHECK_EQ_INT(row.timer.state, CYD_TIMER_RUNNING);
    cyd_row_patch_t bad_value = {.has_value = true};
    snprintf(bad_value.value, sizeof(bad_value.value), "12:00");
    err[0] = '\0';
    CHECK(!cyd_model_patch_row("egg", &bad_value, err, sizeof(err)));
    CHECK_CONTAINS(err, "label only");
    cyd_row_patch_t bad_tone = {.has_tone = true, .tone = CYD_TONE_OK};
    CHECK(!cyd_model_patch_row("egg", &bad_tone, err, sizeof(err)));
    cyd_row_patch_t bad_on = {.has_on = true, .on = true};
    CHECK(!cyd_model_patch_row("egg", &bad_on, err, sizeof(err)));
    CHECK(cyd_model_find_row("egg", &row));
    CHECK_EQ_INT(row.timer.state, CYD_TIMER_RUNNING);

    // A pause tap at/after the deadline does not swallow the completion: the timer stays RUNNING
    // (no event) and the next tick completes it and reports timer_done.
    {
        cyd_row_t t;
        CHECK(cyd_model_find_row("tea", &t));
        CHECK(cyd_model_timer_control("tea", CYD_TIMER_OP_START, 1000, NULL)); // deadline 241000
        bool pause_changed = true;
        CHECK(cyd_model_timer_control("tea", CYD_TIMER_OP_PAUSE, 241000, &pause_changed));
        CHECK(!pause_changed);
        CHECK(cyd_model_find_row("tea", &t));
        CHECK_EQ_INT(t.timer.state, CYD_TIMER_RUNNING);
        char late_done[CYD_ID_LEN];
        CHECK(cyd_model_timer_tick(241000, late_done, sizeof(late_done)));
        CHECK_STR(late_done, "tea");
        CHECK(cyd_model_find_row("tea", &t));
        CHECK_EQ_INT(t.timer.state, CYD_TIMER_DONE);
    }

    // `changed` distinguishes a real control from a no-op (the app only emits an event for a real
    // control).
    bool changed = false;
    CHECK(cyd_model_timer_control("egg", CYD_TIMER_OP_START, 410000, &changed));
    CHECK(!changed); // already running
    CHECK(cyd_model_timer_control("egg", CYD_TIMER_OP_PAUSE, 410000, &changed));
    CHECK(changed);
    CHECK(!cyd_model_timer_control("nope", CYD_TIMER_OP_START, 420000, &changed));
    CHECK(!changed);

    TEST_SUMMARY();
}
