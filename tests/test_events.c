// events.c: the 16-entry ring (order, wrap, dropped count, afterSeq filtering) as the no-journal
// fallback, the durable event journal (wall-clock `at`, `since`, reboot replay, pagination, manual
// compaction), alerts, the single-pending-prompt rule, and presence expiry. FreeRTOS is stubbed.
#include <stdio.h>
#include <string.h>

#include "clock_stub.h"
#include "esp_timer.h"
#include "event_log.h"
#include "events.h"
#include "test.h"

int main(void) {
    char json[4096];
    stub_reset_clock();
    stub_set_epoch(0);
    cyd_events_init();

    // Ring-only (no journal attached): 20 writes wrap a 16-entry ring, drop the oldest four, and
    // keep seq monotonic.
    for (int i = 0; i < 20; i++) {
        char row[16];
        snprintf(row, sizeof(row), "r%d", i);
        CHECK_EQ_INT(cyd_events_add(row, "tap", ""), i + 1);
    }
    CHECK_EQ_INT(cyd_events_next_seq(), 21);
    CHECK_EQ_INT(cyd_events_dropped(), 4);

    uint32_t next = 0;
    CHECK(cyd_events_to_json(0, 0, json, sizeof(json), &next));
    CHECK_EQ_INT(next, 21);
    CHECK_CONTAINS(json, "\"nextSeq\":21");
    CHECK_CONTAINS(json, "\"dropped\":4");
    CHECK_CONTAINS(json, "\"seq\":5");
    CHECK_CONTAINS(json, "\"seq\":20");
    CHECK_CONTAINS(json, "\"row\":\"r19\"");
    CHECK_NOT_CONTAINS(json, "\"seq\":4,");
    CHECK_NOT_CONTAINS(json, "\"at\":"); // unsynced: no fabricated wall-clock stamp

    // afterSeq is an exclusive cursor.
    CHECK(cyd_events_to_json(15, 0, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"seq\":16");
    CHECK_CONTAINS(json, "\"seq\":20");
    CHECK_NOT_CONTAINS(json, "\"seq\":15,");

    // Reading past the newest event is an empty list, not an error.
    CHECK(cyd_events_to_json(100, 0, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"events\":[");
    CHECK_CONTAINS(json, "\"nextSeq\":21");
    CHECK_NOT_CONTAINS(json, "\"seq\":");

    // `since` is a wall-clock filter: events without a stamp never match it.
    CHECK(cyd_events_to_json(0, 1709000000u, json, sizeof(json), &next));
    CHECK_NOT_CONTAINS(json, "\"seq\":");
    CHECK_CONTAINS(json, "\"nextSeq\":21");

    // NULLs fall back to a benign row/kind rather than crashing.
    CHECK_EQ_INT(cyd_events_add(NULL, NULL, NULL), 21);
    CHECK(cyd_events_to_json(0, 0, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"row\":\"\"");
    CHECK_CONTAINS(json, "\"kind\":\"tap\"");

    // --- durable journal ---
    char path[256];
    const char *tmp = getenv("TMPDIR");
    if (tmp == NULL) tmp = "/tmp";
    snprintf(path, sizeof(path), "%s/cyd4agents-events-test.log", tmp);
    remove(path);

    // Record encode/decode is exact, and a corrupt record (field without a NUL) is refused.
    cyd_event_t rec;
    memset(&rec, 0, sizeof(rec));
    rec.seq = 7;
    rec.ts_ms = 1234;
    rec.at = 1709000001u;
    snprintf(rec.row_id, sizeof(rec.row_id), "tea");
    snprintf(rec.kind, sizeof(rec.kind), "tap");
    snprintf(rec.data, sizeof(rec.data), "start");
    uint8_t raw[CYD_EVENT_LOG_RECORD_SIZE];
    CHECK_EQ_INT(cyd_event_log_encode(&rec, raw), CYD_EVENT_LOG_RECORD_SIZE);
    cyd_event_t back;
    CHECK(cyd_event_log_decode(raw, &back));
    CHECK_EQ_INT(back.seq, 7);
    CHECK_EQ_INT(back.ts_ms, 1234);
    CHECK_EQ_INT(back.at, 1709000001u);
    CHECK_STR(back.row_id, "tea");
    CHECK_STR(back.kind, "tap");
    CHECK_STR(back.data, "start");
    memset(raw + 12, 'A', 33); // row_id with no NUL terminator anywhere in its field
    CHECK(!cyd_event_log_decode(raw, &back));

    // With a journal attached, events carry wall-clock `at` and can be filtered by `since`.
    cyd_events_init();
    CHECK(!cyd_event_log_ready()); // init alone is ring-only
    CHECK(cyd_events_log_enable(path));
    CHECK(cyd_event_log_ready());
    stub_set_epoch(1709000000u);
    CHECK_EQ_INT(cyd_events_add("tea", "timer_done", "4m"), 1);
    stub_set_epoch(1709000060u);
    CHECK_EQ_INT(cyd_events_add("light", "tap", "on"), 2);
    // Appends are deferred to the housekeeping tick (I17): nothing is in the journal yet, but
    // events_get merges the un-flushed ring events so a read is immediate.
    CHECK_EQ_INT(cyd_event_log_count(), 0);
    CHECK(cyd_events_to_json(0, 0, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"seq\":2,");
    cyd_events_flush();
    CHECK_EQ_INT(cyd_event_log_count(), 2);
    CHECK(cyd_events_to_json(0, 0, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"seq\":1,");
    CHECK_CONTAINS(json, "\"at\":1709000000");
    CHECK_CONTAINS(json, "\"at\":1709000060");
    CHECK_NOT_CONTAINS(json, "\"more\":true");
    // since is inclusive on the wall-clock stamp.
    CHECK(cyd_events_to_json(0, 1709000060u, json, sizeof(json), &next));
    CHECK_NOT_CONTAINS(json, "\"seq\":1,");
    CHECK_CONTAINS(json, "\"seq\":2,");
    // An unsynced event carries no `at`, so a since filter skips it; an unfiltered read still sees it.
    stub_set_epoch(0);
    CHECK_EQ_INT(cyd_events_add("x", "tap", ""), 3);
    cyd_events_flush();
    CHECK_EQ_INT(cyd_event_log_count(), 3);
    CHECK(cyd_events_to_json(0, 1709000060u, json, sizeof(json), &next));
    CHECK_NOT_CONTAINS(json, "\"seq\":3,");
    CHECK(cyd_events_to_json(0, 0, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"seq\":3,");
    CHECK_NOT_CONTAINS(json, "\"at\":0");

    // Reboot: a fresh init replays the journal, continues seq from the last stored event, and
    // keeps the wall-clock stamps.
    cyd_events_init();
    CHECK(cyd_events_log_enable(path));
    CHECK_EQ_INT(cyd_events_next_seq(), 4);
    CHECK(cyd_events_to_json(0, 0, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"seq\":1,");
    CHECK_CONTAINS(json, "\"seq\":2,");
    CHECK_CONTAINS(json, "\"seq\":3,");
    CHECK_CONTAINS(json, "\"at\":1709000060");
    CHECK(cyd_events_to_json(0, 1709000060u, json, sizeof(json), &next));
    CHECK_CONTAINS(json, "\"seq\":2,");
    CHECK_NOT_CONTAINS(json, "\"seq\":3,");
    CHECK_EQ_INT(cyd_events_add("after_reboot", "tap", ""), 4);
    cyd_events_flush();
    CHECK_EQ_INT(cyd_event_log_count(), 4);
    CHECK_EQ_INT(cyd_events_next_seq(), 5);

    // A partially unreadable journal (first record's row_id lost its NUL): the replay stops, but the
    // header's last_seq still continues seq, so clients holding a cursor are not renumbered to 1.
    {
        FILE *file = fopen(path, "r+b");
        CHECK(file != NULL);
        if (file != NULL) {
            CHECK_EQ_INT((int)fseek(file, CYD_EVENT_LOG_HEADER_SIZE + 12, SEEK_SET), 0);
            char junk[33];
            memset(junk, 'A', sizeof(junk));
            CHECK_EQ_INT((int)fwrite(junk, 1, sizeof(junk), file), 33);
            fclose(file);
        }
        cyd_events_init();
        CHECK(cyd_events_log_enable(path));
        CHECK_EQ_INT(cyd_event_log_count(), 4);
        CHECK_EQ_INT(cyd_events_next_seq(), 5);
        CHECK_EQ_INT(cyd_events_add("recovered", "tap", ""), 5);
    }

    // A reply buffer too small for even the first matching event is an error, never a "more" cursor
    // that cannot advance.
    cyd_events_init();
    remove(path);
    CHECK(cyd_events_log_enable(path));
    CHECK_EQ_INT(cyd_events_add("a", "tap", "x"), 1);
    CHECK(!cyd_events_to_json(0, 0, json, 40, &next));

    // Pagination: a full 64-record history does not fit one small reply; more/nextSeq page it in
    // order, every event exactly once.
    cyd_events_init();
    remove(path);
    CHECK(cyd_events_log_enable(path));
    stub_set_epoch(1709100000u);
    for (int i = 0; i < CYD_EVENT_LOG_CAP; i++) {
        char row[32];
        snprintf(row, sizeof(row), "row-%02d", i);
        CHECK_EQ_INT(cyd_events_add(row, "tap", "x"), i + 1);
        // One tick per event: the ring stages at most 16 events between flushes.
        cyd_events_flush();
    }
    CHECK_EQ_INT(cyd_event_log_count(), CYD_EVENT_LOG_CAP);
    CHECK_EQ_INT(cyd_events_dropped(), 0);
    uint32_t cursor = 0;
    int seen = 0;
    int pages = 0;
    bool more = true;
    while (more && pages < 100) {
        CHECK(cyd_events_to_json(cursor, 0, json, 512, &next));
        more = strstr(json, "\"more\":true") != NULL;
        for (const char *p = json; (p = strstr(p, "\"seq\":")) != NULL; p += 6) {
            seen++;
        }
        CHECK(next > cursor);
        cursor = next;
        pages++;
    }
    CHECK_EQ_INT(seen, CYD_EVENT_LOG_CAP);
    CHECK(pages > 1);
    CHECK_NOT_CONTAINS(json, "\"more\":true");

    // The 65th event compacts the full journal: the oldest 32 are evicted and counted as dropped,
    // the newest 33 remain.
    CHECK_EQ_INT(cyd_events_add("overflow", "tap", ""), 65);
    cyd_events_flush();
    CHECK_EQ_INT(cyd_event_log_count(), CYD_EVENT_LOG_COMPACT_KEEP + 1);
    CHECK_EQ_INT(cyd_events_dropped(), CYD_EVENT_LOG_CAP - CYD_EVENT_LOG_COMPACT_KEEP);
    CHECK(cyd_events_to_json(0, 0, json, sizeof(json), &next));
    CHECK_NOT_CONTAINS(json, "\"seq\":32,");
    CHECK_CONTAINS(json, "\"seq\":33,");
    CHECK_CONTAINS(json, "\"seq\":65,");

    // Back to ring-only for the alert/prompt/presence checks below; remove the temp journal.
    cyd_events_init();
    remove(path);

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

    // Scheduled alerts (alert {at}): invisible until the wall clock reaches at, then visible with
    // their timeout; dismiss cancels one before it is due; a due time or no clock shows it at once.
    cyd_events_init();
    stub_reset_clock();
    stub_set_epoch(1709000000u);
    const uint32_t at = 1709000100u;
    const uint32_t sched = cyd_alerts_add_at("agent", "Later", "body", CYD_TONE_WARN, false, 8000, at);
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 0);
    CHECK(cyd_alerts_to_json(json, sizeof(json)));
    CHECK_NOT_CONTAINS(json, "Later");
    cyd_alerts_tick(); // clock still before `at`
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 0);
    stub_set_epoch(at); // the clock reaches it
    cyd_alerts_tick();
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 1);
    CHECK(cyd_alerts_to_json(json, sizeof(json)));
    CHECK_CONTAINS(json, "Later");
    CHECK(cyd_alerts_dismiss(sched, false));
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 0);
    // Cancelled while still scheduled: it never appears.
    const uint32_t gone = cyd_alerts_add_at("agent", "Gone", "", CYD_TONE_WARN, true, 0, at + 60);
    CHECK(cyd_alerts_dismiss(gone, false));
    stub_set_epoch(at + 120);
    cyd_alerts_tick();
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 0);
    // Visible now (at 0): expires after timeout_ms of monotonic time.
    stub_reset_clock();
    cyd_alerts_add_at("agent", "Now", "", CYD_TONE_OK, false, 5000, 0);
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 1);
    stub_advance_us(4000LL * 1000);
    cyd_alerts_tick();
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 1);
    stub_advance_us(1001LL * 1000);
    cyd_alerts_tick();
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 0);
    // A scheduled time already in the past shows immediately.
    stub_set_epoch(at + 500);
    cyd_alerts_add_at("agent", "Past", "", CYD_TONE_WARN, false, 0, at);
    cyd_alert_t past[1];
    CHECK_EQ_INT(cyd_alerts_active(past, 1), 1);
    CHECK_STR(past[0].title, "Past");
    CHECK(cyd_alerts_dismiss(past[0].id, false));
    CHECK_EQ_INT(cyd_alerts_active(NULL, 8), 0);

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
