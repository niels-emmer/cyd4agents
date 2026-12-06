// Host tests for the two-slot cache's pure selection/validation logic (F4). The real file/NVS work
// cannot run without SPIFFS, so only the decisions that pick a slot and validate a document are
// exercised here; save/load wire those decisions to the filesystem on-device.
#include "screen_store.h"
#include "test.h"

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
    TEST_SUMMARY();
}
