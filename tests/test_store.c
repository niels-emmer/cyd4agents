// Host tests for the two-slot cache's pure selection/validation logic (F4). The real file/NVS work
// cannot run without SPIFFS, so only the decisions that pick a slot, validate a document and
// coalesce a value-only write (M2) are exercised here; save/load wire those decisions to the
// filesystem on-device.
#include <stdio.h>
#include <string.h>

#include "screen_store.h"
#include "screen_store_logic.h"
#include "test.h"

// A canonical document in the exact shape cyd_model_write_json() emits.
static const char *k_base =
    "{\"rev\":5,\"title\":\"Desk\",\"theme\":\"slate\",\"rows\":["
    "{\"id\":\"temp\",\"type\":\"status\",\"label\":\"Temp\",\"value\":\"21.5\",\"unit\":\"C\","
    "\"tone\":\"ok\"},"
    "{\"id\":\"lamp\",\"type\":\"toggle\",\"label\":\"Lamp\",\"on\":true,"
    "\"entity\":\"light.lamp\"},"
    "{\"id\":\"items\",\"type\":\"multi_status\",\"label\":\"Sensors\",\"items\":["
    "{\"label\":\"A\",\"value\":\"1\"},{\"label\":\"B\",\"value\":\"2\"}]}]}";

static cyd_screen_doc_diff_t diff_of(const char *variant) {
    return cyd_screen_doc_compare(k_base, strlen(k_base), variant, strlen(variant));
}

static void test_doc_compare(void) {
    // Identical bytes, and a document that differs only in device-owned rev.
    CHECK_EQ_INT(diff_of(k_base), CYD_SCREEN_DOC_IDENTICAL);
    static const char *rev_only =
        "{\"rev\":99,\"title\":\"Desk\",\"theme\":\"slate\",\"rows\":["
        "{\"id\":\"temp\",\"type\":\"status\",\"label\":\"Temp\",\"value\":\"21.5\","
        "\"unit\":\"C\",\"tone\":\"ok\"},"
        "{\"id\":\"lamp\",\"type\":\"toggle\",\"label\":\"Lamp\",\"on\":true,"
        "\"entity\":\"light.lamp\"},"
        "{\"id\":\"items\",\"type\":\"multi_status\",\"label\":\"Sensors\",\"items\":["
        "{\"label\":\"A\",\"value\":\"1\"},{\"label\":\"B\",\"value\":\"2\"}]}]}";
    CHECK_EQ_INT(diff_of(rev_only), CYD_SCREEN_DOC_IDENTICAL);

    // Live values only: a status value/tone, a toggle on/off, a multi_status item value.
    static const char *status_value =
        "{\"rev\":6,\"title\":\"Desk\",\"theme\":\"slate\",\"rows\":["
        "{\"id\":\"temp\",\"type\":\"status\",\"label\":\"Temp\",\"value\":\"22\",\"unit\":\"C\","
        "\"tone\":\"warn\"},"
        "{\"id\":\"lamp\",\"type\":\"toggle\",\"label\":\"Lamp\",\"on\":true,"
        "\"entity\":\"light.lamp\"},"
        "{\"id\":\"items\",\"type\":\"multi_status\",\"label\":\"Sensors\",\"items\":["
        "{\"label\":\"A\",\"value\":\"1\"},{\"label\":\"B\",\"value\":\"2\"}]}]}";
    CHECK_EQ_INT(diff_of(status_value), CYD_SCREEN_DOC_VALUE_ONLY);
    static const char *toggle_value =
        "{\"rev\":6,\"title\":\"Desk\",\"theme\":\"slate\",\"rows\":["
        "{\"id\":\"temp\",\"type\":\"status\",\"label\":\"Temp\",\"value\":\"21.5\","
        "\"unit\":\"C\",\"tone\":\"ok\"},"
        "{\"id\":\"lamp\",\"type\":\"toggle\",\"label\":\"Lamp\",\"on\":false,"
        "\"entity\":\"light.lamp\"},"
        "{\"id\":\"items\",\"type\":\"multi_status\",\"label\":\"Sensors\",\"items\":["
        "{\"label\":\"A\",\"value\":\"1\"},{\"label\":\"B\",\"value\":\"2\"}]}]}";
    CHECK_EQ_INT(diff_of(toggle_value), CYD_SCREEN_DOC_VALUE_ONLY);
    static const char *item_value =
        "{\"rev\":6,\"title\":\"Desk\",\"theme\":\"slate\",\"rows\":["
        "{\"id\":\"temp\",\"type\":\"status\",\"label\":\"Temp\",\"value\":\"21.5\","
        "\"unit\":\"C\",\"tone\":\"ok\"},"
        "{\"id\":\"lamp\",\"type\":\"toggle\",\"label\":\"Lamp\",\"on\":true,"
        "\"entity\":\"light.lamp\"},"
        "{\"id\":\"items\",\"type\":\"multi_status\",\"label\":\"Sensors\",\"items\":["
        "{\"label\":\"A\",\"value\":\"3\"},{\"label\":\"B\",\"value\":\"2\"}]}]}";
    CHECK_EQ_INT(diff_of(item_value), CYD_SCREEN_DOC_VALUE_ONLY);

    // Structural changes must write immediately: a label, title, theme, entity or a new row.
    static const char *label_changed =
        "{\"rev\":6,\"title\":\"Desk\",\"theme\":\"slate\",\"rows\":["
        "{\"id\":\"temp\",\"type\":\"status\",\"label\":\"Temperature\",\"value\":\"21.5\","
        "\"unit\":\"C\",\"tone\":\"ok\"},"
        "{\"id\":\"lamp\",\"type\":\"toggle\",\"label\":\"Lamp\",\"on\":true,"
        "\"entity\":\"light.lamp\"},"
        "{\"id\":\"items\",\"type\":\"multi_status\",\"label\":\"Sensors\",\"items\":["
        "{\"label\":\"A\",\"value\":\"1\"},{\"label\":\"B\",\"value\":\"2\"}]}]}";
    CHECK_EQ_INT(diff_of(label_changed), CYD_SCREEN_DOC_STRUCTURAL);
    static const char *title_changed =
        "{\"rev\":6,\"title\":\"Office\",\"theme\":\"slate\",\"rows\":["
        "{\"id\":\"temp\",\"type\":\"status\",\"label\":\"Temp\",\"value\":\"21.5\","
        "\"unit\":\"C\",\"tone\":\"ok\"},"
        "{\"id\":\"lamp\",\"type\":\"toggle\",\"label\":\"Lamp\",\"on\":true,"
        "\"entity\":\"light.lamp\"},"
        "{\"id\":\"items\",\"type\":\"multi_status\",\"label\":\"Sensors\",\"items\":["
        "{\"label\":\"A\",\"value\":\"1\"},{\"label\":\"B\",\"value\":\"2\"}]}]}";
    CHECK_EQ_INT(diff_of(title_changed), CYD_SCREEN_DOC_STRUCTURAL);
    static const char *theme_changed =
        "{\"rev\":6,\"title\":\"Desk\",\"theme\":\"paper\",\"rows\":["
        "{\"id\":\"temp\",\"type\":\"status\",\"label\":\"Temp\",\"value\":\"21.5\","
        "\"unit\":\"C\",\"tone\":\"ok\"},"
        "{\"id\":\"lamp\",\"type\":\"toggle\",\"label\":\"Lamp\",\"on\":true,"
        "\"entity\":\"light.lamp\"},"
        "{\"id\":\"items\",\"type\":\"multi_status\",\"label\":\"Sensors\",\"items\":["
        "{\"label\":\"A\",\"value\":\"1\"},{\"label\":\"B\",\"value\":\"2\"}]}]}";
    CHECK_EQ_INT(diff_of(theme_changed), CYD_SCREEN_DOC_STRUCTURAL);
    static const char *entity_changed =
        "{\"rev\":6,\"title\":\"Desk\",\"theme\":\"slate\",\"rows\":["
        "{\"id\":\"temp\",\"type\":\"status\",\"label\":\"Temp\",\"value\":\"21.5\","
        "\"unit\":\"C\",\"tone\":\"ok\"},"
        "{\"id\":\"lamp\",\"type\":\"toggle\",\"label\":\"Lamp\",\"on\":true,"
        "\"entity\":\"light.desk\"},"
        "{\"id\":\"items\",\"type\":\"multi_status\",\"label\":\"Sensors\",\"items\":["
        "{\"label\":\"A\",\"value\":\"1\"},{\"label\":\"B\",\"value\":\"2\"}]}]}";
    CHECK_EQ_INT(diff_of(entity_changed), CYD_SCREEN_DOC_STRUCTURAL);
    static const char *row_added =
        "{\"rev\":6,\"title\":\"Desk\",\"theme\":\"slate\",\"rows\":["
        "{\"id\":\"temp\",\"type\":\"status\",\"label\":\"Temp\",\"value\":\"21.5\","
        "\"unit\":\"C\",\"tone\":\"ok\"},"
        "{\"id\":\"lamp\",\"type\":\"toggle\",\"label\":\"Lamp\",\"on\":true,"
        "\"entity\":\"light.lamp\"},"
        "{\"id\":\"items\",\"type\":\"multi_status\",\"label\":\"Sensors\",\"items\":["
        "{\"label\":\"A\",\"value\":\"1\"},{\"label\":\"B\",\"value\":\"2\"}]},"
        "{\"type\":\"divider\"}]}";
    CHECK_EQ_INT(diff_of(row_added), CYD_SCREEN_DOC_STRUCTURAL);

    // Malformed input is never deferred.
    CHECK_EQ_INT(cyd_screen_doc_compare(NULL, 0, k_base, strlen(k_base)),
                 CYD_SCREEN_DOC_INVALID);
    CHECK_EQ_INT(cyd_screen_doc_compare("{\"rev\":1", 8, k_base, strlen(k_base)),
                 CYD_SCREEN_DOC_INVALID);
    CHECK_EQ_INT(cyd_screen_doc_compare("[]", 2, k_base, strlen(k_base)),
                 CYD_SCREEN_DOC_INVALID);

    // A brace/quote inside a string does not confuse the scanner; only rev differs.
    static const char *tricky_a =
        "{\"rev\":1,\"title\":\"a\\\"}b\",\"theme\":\"slate\",\"rows\":["
        "{\"id\":\"s\",\"type\":\"status\",\"label\":\"S\",\"value\":\"x{y}\",\"tone\":\"ok\"}]}";
    static const char *tricky_b =
        "{\"rev\":2,\"title\":\"a\\\"}b\",\"theme\":\"slate\",\"rows\":["
        "{\"id\":\"s\",\"type\":\"status\",\"label\":\"S\",\"value\":\"x{y}\",\"tone\":\"ok\"}]}";
    CHECK_EQ_INT(cyd_screen_doc_compare(tricky_a, strlen(tricky_a), tricky_b, strlen(tricky_b)),
                 CYD_SCREEN_DOC_IDENTICAL);
}

static void test_write_policy(void) {
    // No baseline (first document after boot) always writes.
    CHECK_EQ_INT(cyd_screen_store_write_action(CYD_SCREEN_DOC_STRUCTURAL, false, true),
                 CYD_STORE_WRITE_NOW);
    CHECK_EQ_INT(cyd_screen_store_write_action(CYD_SCREEN_DOC_VALUE_ONLY, false, true),
                 CYD_STORE_WRITE_NOW);
    // Identical content is skipped only once a baseline exists; the first save must still persist.
    CHECK_EQ_INT(cyd_screen_store_write_action(CYD_SCREEN_DOC_IDENTICAL, false, true),
                 CYD_STORE_WRITE_NOW);
    // Structural changes write promptly; values coalesce only where a flush timer exists.
    CHECK_EQ_INT(cyd_screen_store_write_action(CYD_SCREEN_DOC_STRUCTURAL, true, true),
                 CYD_STORE_WRITE_NOW);
    CHECK_EQ_INT(cyd_screen_store_write_action(CYD_SCREEN_DOC_VALUE_ONLY, true, true),
                 CYD_STORE_WRITE_DEFER);
    CHECK_EQ_INT(cyd_screen_store_write_action(CYD_SCREEN_DOC_VALUE_ONLY, true, false),
                 CYD_STORE_WRITE_NOW);
    CHECK_EQ_INT(cyd_screen_store_write_action(CYD_SCREEN_DOC_IDENTICAL, true, true),
                 CYD_STORE_WRITE_SKIP);
    CHECK_EQ_INT(cyd_screen_store_write_action(CYD_SCREEN_DOC_INVALID, true, true),
                 CYD_STORE_WRITE_NOW);

    // Flush is due on the timer tick, and forced by a load; never when clean.
    CHECK(cyd_screen_store_flush_due(true, true, false));
    CHECK(cyd_screen_store_flush_due(true, false, true));
    CHECK(!cyd_screen_store_flush_due(false, true, true));
}

// Mirrors the store's decision loop (without SPIFFS) to measure how many writes a burst costs.
static int simulate_burst(int updates, bool structural_in_the_middle) {
    char baseline[512];
    char doc[512];
    int writes = 0;
    bool have = false;
    bool dirty = false;
    for (int i = 0; i <= updates; i++) {
        const bool changed = structural_in_the_middle && i >= updates / 2;
        snprintf(doc, sizeof(doc),
                 "{\"rev\":%d,\"title\":\"Burst\",\"theme\":\"slate\",\"rows\":["
                 "{\"id\":\"v\",\"type\":\"status\",\"label\":\"%s\",\"value\":\"%d\","
                 "\"tone\":\"ok\"}]}",
                 i + 1, changed ? "Changed" : "Burst", i);
        const cyd_screen_doc_diff_t diff =
            have ? cyd_screen_doc_compare(baseline, strlen(baseline), doc, strlen(doc))
                 : CYD_SCREEN_DOC_STRUCTURAL;
        const cyd_store_write_action_t action =
            cyd_screen_store_write_action(diff, have, true);
        if (action == CYD_STORE_WRITE_NOW) {
            writes++;
            dirty = false;
        } else if (action == CYD_STORE_WRITE_DEFER) {
            dirty = true;
        }
        snprintf(baseline, sizeof(baseline), "%s", doc);
        have = true;
    }
    // A quiet tick after the burst.
    if (cyd_screen_store_flush_due(dirty, true, false)) {
        writes++;
        dirty = false;
    }
    return writes;
}

static void test_burst_write_count(void) {
    // The initial screen plus one flush for the whole run of 49 value updates.
    CHECK_EQ_INT(simulate_burst(49, false), 2);
    // 200 updates still cost two writes: no per-update flash write.
    CHECK_EQ_INT(simulate_burst(200, false), 2);
    // A structural change in the middle is written at once, then the remaining values coalesce.
    CHECK_EQ_INT(simulate_burst(49, true), 3);
}

static void test_doc_validation(void) {
    CHECK(!cyd_screen_doc_valid(0, 4096));       // empty
    CHECK(!cyd_screen_doc_valid(4096, 4096));    // fills the buffer: no room for NUL
    CHECK(cyd_screen_doc_valid(4095, 4096));     // largest usable
    CHECK(cyd_screen_doc_valid(2, 4096));        // "{}"
    CHECK(cyd_screen_doc_valid(1, 1 + 1));       // one byte below cap
}

static void test_inactive_slot(void) {
    CHECK_EQ_INT(cyd_screen_inactive_slot(0), 1);
    CHECK_EQ_INT(cyd_screen_inactive_slot(1), 0);
}

static void test_choose_slot(void) {
    // Committed slot is readable and wins.
    CHECK_EQ_INT(cyd_screen_choose_slot(true, 0, true, true), 0);
    CHECK_EQ_INT(cyd_screen_choose_slot(true, 1, true, true), 1);

    // Committed slot unreadable: fall back to the other valid slot.
    CHECK_EQ_INT(cyd_screen_choose_slot(true, 0, false, true), 1);
    CHECK_EQ_INT(cyd_screen_choose_slot(true, 1, true, false), 0);

    // No pointer yet: prefer slot 0, then slot 1.
    CHECK_EQ_INT(cyd_screen_choose_slot(false, 0, true, true), 0);
    CHECK_EQ_INT(cyd_screen_choose_slot(false, 0, false, true), 1);
    CHECK_EQ_INT(cyd_screen_choose_slot(false, 0, true, false), 0);

    // Out-of-range pointer is ignored in favour of a valid slot.
    CHECK_EQ_INT(cyd_screen_choose_slot(true, 5, true, false), 0);
    CHECK_EQ_INT(cyd_screen_choose_slot(true, 200, false, true), 1);

    // A torn save that leaves the committed slot invalid must never hide both copies.
    CHECK_EQ_INT(cyd_screen_choose_slot(true, 0, false, false), -1);
    CHECK_EQ_INT(cyd_screen_choose_slot(false, 0, false, false), -1);
}

int main(void) {
    test_doc_validation();
    test_inactive_slot();
    test_choose_slot();
    test_doc_compare();
    test_write_policy();
    test_burst_write_count();
    TEST_SUMMARY();
}
