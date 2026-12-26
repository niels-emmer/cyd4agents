// Pure UI rules: thermostat clamping/stepping, modal geometry, scene-bar slot splitting, message
// line/ellipsis limits and the status-modal uptime/temperature formatters. No LVGL: ui_logic.h is
// header-only by design, so these are the parts a wrong edit can break invisibly on the panel.
#include <stdio.h>
#include <string.h>

#include "test.h"
#include "ui/ui_logic.h"
#include "ui/ui_sig_logic.h"

static void test_clamp(void) {
    // Inside the range, already on the grid.
    CHECK_EQ_INT(cyd_ui_clamp_milli(22000, 16000, 28000, 500), 22000);
    // Below the minimum and above the maximum clamp first.
    CHECK_EQ_INT(cyd_ui_clamp_milli(10000, 16000, 28000, 500), 16000);
    CHECK_EQ_INT(cyd_ui_clamp_milli(40000, 16000, 28000, 500), 28000);
    // Between steps snaps to the nearest 0.5 degree from the anchored minimum.
    CHECK_EQ_INT(cyd_ui_clamp_milli(21370, 16000, 28000, 500), 21500);
    CHECK_EQ_INT(cyd_ui_clamp_milli(21240, 16000, 28000, 500), 21000);
    // A zero step is a plain clamp.
    CHECK_EQ_INT(cyd_ui_clamp_milli(22222, 16000, 28000, 0), 22222);
    // A reversed range is normalised rather than producing nonsense.
    CHECK_EQ_INT(cyd_ui_clamp_milli(22000, 28000, 16000, 500), 22000);
    CHECK_EQ_INT(cyd_ui_clamp_milli(50000, 28000, 16000, 500), 28000);
}

static void test_step(void) {
    CHECK_EQ_INT(cyd_ui_step_milli(22000, +1, 16000, 28000, 500), 22500);
    CHECK_EQ_INT(cyd_ui_step_milli(22000, -1, 16000, 28000, 500), 21500);
    // Step presses never leave the range.
    CHECK_EQ_INT(cyd_ui_step_milli(28000, +1, 16000, 28000, 500), 28000);
    CHECK_EQ_INT(cyd_ui_step_milli(16000, -1, 16000, 28000, 500), 16000);
    // An off-grid value snaps onto the grid on the next press.
    CHECK_EQ_INT(cyd_ui_step_milli(21370, +1, 16000, 28000, 500), 22000);
}

static void test_geometry(void) {
    const cyd_ui_rect_t rect = cyd_ui_modal_card(320, 240, 10, 12);
    CHECK_EQ_INT(rect.x, 10);
    CHECK_EQ_INT(rect.y, 12);
    CHECK_EQ_INT(rect.w, 300);
    CHECK_EQ_INT(rect.h, 216);
    // Negative margins collapse to the screen edge; the card never leaves the panel.
    const cyd_ui_rect_t edge = cyd_ui_modal_card(320, 240, -5, -5);
    CHECK_EQ_INT(edge.x, 0);
    CHECK_EQ_INT(edge.y, 0);
    CHECK_EQ_INT(edge.w, 320);
    CHECK_EQ_INT(edge.h, 240);
    // A card larger than the screen is trimmed to the screen.
    const cyd_ui_rect_t over = cyd_ui_modal_card(100, 80, 60, 50);
    CHECK_EQ_INT(over.w, 0);
    CHECK_EQ_INT(over.h, 0);
}

static void test_scene_slots(void) {
    int x = -1;
    int w = -1;
    // Three equal slots with 4 px gaps fill 304 px exactly.
    cyd_ui_scene_slot(304, 3, 4, 0, &x, &w);
    CHECK_EQ_INT(x, 0);
    CHECK_EQ_INT(w, 99);
    cyd_ui_scene_slot(304, 3, 4, 1, &x, &w);
    CHECK_EQ_INT(x, 103);
    CHECK_EQ_INT(w, 99);
    cyd_ui_scene_slot(304, 3, 4, 2, &x, &w);
    CHECK_EQ_INT(x, 206);
    CHECK_EQ_INT(w, 98);
    CHECK_EQ_INT(x + w, 304);

    // A single slot takes the whole width.
    cyd_ui_scene_slot(300, 1, 4, 0, &x, &w);
    CHECK_EQ_INT(x, 0);
    CHECK_EQ_INT(w, 300);

    // Four slots leave three gaps.
    cyd_ui_scene_slot(304, 4, 4, 3, &x, &w);
    CHECK_EQ_INT(x + w, 304);

    // Out-of-range input is safe.
    cyd_ui_scene_slot(300, 0, 4, 0, &x, &w);
    CHECK_EQ_INT(w, 0);
    cyd_ui_scene_slot(300, 2, 4, 99, &x, &w);
    CHECK_EQ_INT(x + w, 300);
}

static void test_message(void) {
    // A short note is one line, no ellipsis.
    CHECK_EQ_INT(cyd_ui_message_lines(20, 40, 2), 1);
    CHECK(!cyd_ui_message_needs_ellipsis(20, 40, 2));
    // Boundary: exactly two lines' worth still fits.
    CHECK_EQ_INT(cyd_ui_message_lines(80, 40, 2), 2);
    CHECK(!cyd_ui_message_needs_ellipsis(80, 40, 2));
    // One character past the two-line budget needs the ellipsis and clamps to two lines.
    CHECK_EQ_INT(cyd_ui_message_lines(81, 40, 2), 2);
    CHECK(cyd_ui_message_needs_ellipsis(81, 40, 2));
    // Empty input is zero lines.
    CHECK_EQ_INT(cyd_ui_message_lines(0, 40, 2), 0);
    CHECK(!cyd_ui_message_needs_ellipsis(0, 40, 2));
}

static void test_formatters(void) {
    char out[32];
    cyd_ui_format_milli(22000, out, sizeof(out));
    CHECK_STR(out, "22");
    cyd_ui_format_milli(21500, out, sizeof(out));
    CHECK_STR(out, "21.5");
    cyd_ui_format_milli(21370, out, sizeof(out));
    CHECK_STR(out, "21.37");
    cyd_ui_format_milli(-3250, out, sizeof(out));
    CHECK_STR(out, "-3.25");
    cyd_ui_format_milli(0, out, sizeof(out));
    CHECK_STR(out, "0");

    cyd_ui_format_uptime(59, out, sizeof(out));
    CHECK_STR(out, "59s");
    cyd_ui_format_uptime(65, out, sizeof(out));
    CHECK_STR(out, "1m 5s");
    cyd_ui_format_uptime(3725, out, sizeof(out));
    CHECK_STR(out, "1h 2m");
    cyd_ui_format_uptime(90061, out, sizeof(out));
    CHECK_STR(out, "1d 1h 1m");

    // Clock text: local HH:MM and short date from a local epoch; unsynced (0) shows --:-- and "".
    // Footer date-time: dd-mmm-yy hh:mm am/pm; empty while unsynced; 12-hour edge cases.
    cyd_ui_format_footer_datetime(0, out, sizeof(out));
    CHECK_STR(out, "");
    cyd_ui_format_footer_datetime(1798289471u, out, sizeof(out));
    CHECK_STR(out, "26-Dec-26 12:51 pm");
    cyd_ui_format_footer_datetime(1798329903u, out, sizeof(out));
    CHECK_STR(out, "27-Dec-26 12:05 am");
    cyd_ui_format_footer_datetime(1798286703u, out, sizeof(out));
    CHECK_STR(out, "26-Dec-26 12:05 pm");
    cyd_ui_format_footer_datetime(1798290303u, out, sizeof(out));
    CHECK_STR(out, "26-Dec-26 01:05 pm");
    cyd_ui_format_footer_datetime(1798272303u, out, sizeof(out));
    CHECK_STR(out, "26-Dec-26 08:05 am");
    cyd_ui_format_footer_datetime(1798243200u, out, sizeof(out)); // midnight
    CHECK_STR(out, "26-Dec-26 12:00 am");
    cyd_ui_format_footer_datetime(1798286400u, out, sizeof(out)); // noon
    CHECK_STR(out, "26-Dec-26 12:00 pm");
    cyd_ui_format_footer_datetime(1798329540u, out, sizeof(out));
    CHECK_STR(out, "26-Dec-26 11:59 pm");
    cyd_ui_format_footer_datetime(946684740u, out, sizeof(out)); // century rollover, 2-digit year
    CHECK_STR(out, "31-Dec-99 11:59 pm");
    cyd_ui_format_footer_datetime(946684800u, out, sizeof(out));
    CHECK_STR(out, "01-Jan-00 12:00 am");

    cyd_ui_format_hhmm(0, out, sizeof(out));
    CHECK_STR(out, "--:--");
    cyd_ui_format_clock_date(0, out, sizeof(out));
    CHECK_STR(out, "");
    // 1798272303 = 2026-12-26 08:05 UTC (a Saturday); +16 h rolls to Sunday 00:05.
    cyd_ui_format_hhmm(1798272303u, out, sizeof(out));
    CHECK_STR(out, "08:05");
    cyd_ui_format_clock_date(1798272303u, out, sizeof(out));
    CHECK_STR(out, "Sat 26 Dec");
    cyd_ui_format_hhmm(1798272303u + 16u * 3600u, out, sizeof(out));
    CHECK_STR(out, "00:05");
    cyd_ui_format_clock_date(1798272303u + 16u * 3600u, out, sizeof(out));
    CHECK_STR(out, "Sun 27 Dec");

    // Timer countdown: M:SS (minutes may exceed 59), H:MM:SS from an hour, 0:00 at zero.
    cyd_ui_format_countdown(0, out, sizeof(out));
    CHECK_STR(out, "0:00");
    cyd_ui_format_countdown(9, out, sizeof(out));
    CHECK_STR(out, "0:09");
    cyd_ui_format_countdown(240, out, sizeof(out));
    CHECK_STR(out, "4:00");
    cyd_ui_format_countdown(3599, out, sizeof(out));
    CHECK_STR(out, "59:59");
    cyd_ui_format_countdown(3600, out, sizeof(out));
    CHECK_STR(out, "1:00:00");
    cyd_ui_format_countdown(3661, out, sizeof(out));
    CHECK_STR(out, "1:01:01");
    cyd_ui_format_countdown(86400, out, sizeof(out));
    CHECK_STR(out, "24:00:00");

    // Message timestamps: UTC civil date, empty when the clock is unset (0).
    cyd_ui_format_timestamp(0, out, sizeof(out));
    CHECK_STR(out, "");
    cyd_ui_format_timestamp(1704067200u, out, sizeof(out));
    CHECK_STR(out, "2024-01-01 00:00 UTC");
    cyd_ui_format_timestamp(1735689599u, out, sizeof(out));
    CHECK_STR(out, "2024-12-31 23:59 UTC");
    cyd_ui_format_timestamp(951782400u, out, sizeof(out));
    CHECK_STR(out, "2000-02-29 00:00 UTC");
    cyd_ui_format_timestamp(1798295400u, out, sizeof(out));
    CHECK_STR(out, "2026-12-26 14:30 UTC");
}

static void test_main_status_sig_inputs(void) {
    // Only the strip/badge state feeds the main signature. Heap, uptime, SSID, IP, hostname and the
    // HA URL cannot influence it: they are not parameters (M3).
    const uint32_t base = cyd_ui_main_status_sig(2166136261u, true, false);
    CHECK_EQ_INT(base, cyd_ui_main_status_sig(2166136261u, true, false));
    CHECK(base != cyd_ui_main_status_sig(2166136261u, false, false));
    CHECK(base != cyd_ui_main_status_sig(2166136261u, true, true));
}

static void test_sheet_rebuild_sig_inputs(void) {
    const cyd_ui_sheet_sig_t base = {
        .wifi = true,
        .ha = true,
        .prompt_active = false,
        .prompt_id = 0,
        .ssid = "home",
        .ip = "192.168.1.42",
        .hostname = "cyd4agents",
        .fw = "0.2.6",
        .ha_url = "http://ha.local:8123",
    };
    const uint32_t sig = cyd_ui_sheet_rebuild_sig(&base);
    CHECK_EQ_INT(sig, cyd_ui_sheet_rebuild_sig(&base));

    // Every identity/layout field the sheet shows forces a rebuild when it changes.
    cyd_ui_sheet_sig_t v = base;
    v.wifi = false;
    CHECK(sig != cyd_ui_sheet_rebuild_sig(&v));
    v = base;
    v.ha = false;
    CHECK(sig != cyd_ui_sheet_rebuild_sig(&v));
    v = base;
    v.prompt_active = true;
    v.prompt_id = 7;
    CHECK(sig != cyd_ui_sheet_rebuild_sig(&v));
    v = base;
    v.ssid = "other";
    CHECK(sig != cyd_ui_sheet_rebuild_sig(&v));
    v = base;
    v.ip = "10.0.0.2";
    CHECK(sig != cyd_ui_sheet_rebuild_sig(&v));
    v = base;
    v.hostname = "renamed";
    CHECK(sig != cyd_ui_sheet_rebuild_sig(&v));
    v = base;
    v.fw = "0.2.7";
    CHECK(sig != cyd_ui_sheet_rebuild_sig(&v));
    v = base;
    v.ha_url = "http://other:8123";
    CHECK(sig != cyd_ui_sheet_rebuild_sig(&v));

    // Heap, free-block, uptime and model rev are deliberately absent from the struct: they are
    // refreshed in place, so a heartbeat cannot delete and recreate the sheet (M7).
}

int main(void) {
    test_clamp();
    test_step();
    test_geometry();
    test_scene_slots();
    test_message();
    test_formatters();
    test_main_status_sig_inputs();
    test_sheet_rebuild_sig_inputs();
    TEST_SUMMARY();
}
