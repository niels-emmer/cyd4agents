// events.c: the 16-entry ring (order, wrap, dropped count, afterSeq filtering), alerts, the
// single-pending-prompt rule, and presence expiry. FreeRTOS is stubbed with pthreads.
#include <stdio.h>
#include <string.h>

#include "esp_timer.h"
#include "events.h"
#include "test.h"

int main(void) {
    char json[4096];
    stub_reset_clock();
    cyd_events_init();

    // Ring: 20 writes wrap a 16-entry ring, drop the oldest four, and keep seq monotonic.
    for (int i = 0; i < 20; i++) {
        char row[16];
        snprintf(row, sizeof(row), "r%d", i);
        CHECK_EQ_INT(cyd_events_add(row, "tap", ""), i + 1);
    }
    CHECK_EQ_INT(cyd_events_next_seq(), 21);
    CHECK_EQ_INT(cyd_events_dropped(), 4);

    uint32_t next = 0;
    CHECK(cyd_events_to_json(0, json, sizeof(json), &next));
    CHECK_EQ_INT(next, 21);
    CHECK_CONTAINS(json, "\"nextSeq\":21");
    CHECK_CONTAINS(json, "\"dropped\":4");
    CHECK_CONTAINS(json, "\"seq\":5");
    CHECK_CONTAINS(json, "\"seq\":20");
    CHECK_CONTAINS(json, "\"row\":\"r19\"");
    CHECK_NOT_CONTAINS(json, "\"seq\":4,");

    // afterSeq is an exclusive cursor.
    CHECK(cyd_events_to_json(15, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"seq\":16");
    CHECK_CONTAINS(json, "\"seq\":20");
    CHECK_NOT_CONTAINS(json, "\"seq\":15,");

    // Reading past the newest event is an empty list, not an error.
    CHECK(cyd_events_to_json(100, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"events\":[");
    CHECK_CONTAINS(json, "\"nextSeq\":21");
    CHECK_NOT_CONTAINS(json, "\"seq\":");

    // NULLs fall back to a benign row/kind rather than crashing.
    CHECK_EQ_INT(cyd_events_add(NULL, NULL, NULL), 21);
    CHECK(cyd_events_to_json(0, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"row\":\"\"");
    CHECK_CONTAINS(json, "\"kind\":\"tap\"");

    // Alerts: add, list, dismiss (unknown is false), and the 4-slot replacement policy.
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 0);
    const uint32_t a1 = cyd_alerts_add("agent", "Title A", "Body A", CYD_TONE_WARN, false, 0);
    const uint32_t a2 = cyd_alerts_add("agent", "Title B", "", CYD_TONE_ERR, true, 0);
    CHECK(a1 != a2);
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 2);
    CHECK(cyd_alerts_to_json(json, sizeof(json)));
    CHECK_CONTAINS(json, "\"title\":\"Title A\"");
    CHECK_CONTAINS(json, "\"sticky\":true");
    CHECK(!cyd_alerts_dismiss(a1 + a2 + 100, false));
    CHECK(cyd_alerts_dismiss(a1, false));
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 1);
    for (int i = 0; i < 5; i++) {
        cyd_alerts_add("agent", "Flood", "", CYD_TONE_WARN, false, 0);
    }
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), CYD_ALERTS_MAX);

    // Prompts: exactly one pending; a second ask replaces the first; an answer resolves it.
    cyd_prompt_option_t options[2];
    memset(options, 0, sizeof(options));
    snprintf(options[0].id, sizeof(options[0].id), "yes");
    snprintf(options[0].label, sizeof(options[0].label), "Yes");
    snprintf(options[1].id, sizeof(options[1].id), "no");
    snprintf(options[1].label, sizeof(options[1].label), "No");

    cyd_prompt_t created;
    char err[96];
    CHECK(!cyd_prompt_ask("agent", "Q?", options, 0, false, &created, err, sizeof(err)));
    CHECK(cyd_prompt_ask("agent", "First?", options, 1, false, &created, err, sizeof(err)));
    const uint32_t first = created.id;
    cyd_prompt_t second;
    CHECK(cyd_prompt_ask("agent", "Second?", options, 2, true, &second, err, sizeof(err)));
    CHECK(second.id != first);
    CHECK_EQ_INT(second.option_count, 2);
    CHECK(second.urgent);

    // Waiting on an id that is not pending is refused without blocking.
    char option[32];
    bool timed_out = false, replaced = false, cancelled = false;
    CHECK(!cyd_prompt_wait(first + 999, 0, option, sizeof(option), &timed_out, &replaced, &cancelled));

    CHECK(cyd_prompt_answer(second.id, "no"));
    cyd_prompt_t snapshot;
    CHECK(!cyd_prompt_snapshot(&snapshot)); // answered prompts are no longer active
    CHECK(snapshot.answered);
    CHECK_STR(snapshot.answer, "no");
    CHECK(!cyd_prompt_answer(second.id, "yes")); // already answered

    // Presence is fresh until 60 s pass.
    cyd_presence_set("Claude", "thinking", "planning");
    char presence[96];
    CHECK(cyd_presence_text(presence, sizeof(presence)));
    CHECK_CONTAINS(presence, "Claude");
    CHECK_CONTAINS(presence, "planning");
    stub_advance_us(61LL * 1000 * 1000);
    CHECK(!cyd_presence_text(presence, sizeof(presence)));
    CHECK_STR(presence, "");

    TEST_SUMMARY();
}
