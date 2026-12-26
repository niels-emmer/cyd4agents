// Display-policy pure rules: HH:MM parsing/formatting, local time with a fixed UTC offset, quiet
// window test (including wrap past midnight), theme override and the prompt-pending brightness
// exception.
#include <stdio.h>
#include <string.h>

#include "display_policy_logic.h"
#include "test.h"

int main(void) {
    // Defaults: everything off, so an unconfigured device behaves exactly as before.
    cyd_display_policy_t p = cyd_policy_default();
    CHECK(!p.quiet_enabled);
    CHECK(!p.theme_schedule);
    CHECK_EQ_INT(p.tz_offset_min, 0);
    CHECK_EQ_INT(p.quiet_from_min, 22 * 60);
    CHECK_EQ_INT(p.quiet_to_min, 7 * 60);
    CHECK_EQ_INT(p.quiet_brightness, 10);
    CHECK_EQ_INT(p.day_theme, CYD_THEME_SLATE);
    CHECK_EQ_INT(p.night_theme, CYD_THEME_CONTRAST);

    // HH:MM parse/format.
    uint16_t minutes = 0;
    CHECK(cyd_policy_parse_hhmm("00:00", &minutes));
    CHECK_EQ_INT(minutes, 0);
    CHECK(cyd_policy_parse_hhmm("22:00", &minutes));
    CHECK_EQ_INT(minutes, 1320);
    CHECK(cyd_policy_parse_hhmm("07:30", &minutes));
    CHECK_EQ_INT(minutes, 450);
    CHECK(cyd_policy_parse_hhmm("23:59", &minutes));
    CHECK_EQ_INT(minutes, 1439);
    CHECK(!cyd_policy_parse_hhmm("24:00", &minutes));
    CHECK(!cyd_policy_parse_hhmm("22:60", &minutes));
    CHECK(!cyd_policy_parse_hhmm("7:00", &minutes));
    CHECK(!cyd_policy_parse_hhmm("22-00", &minutes));
    CHECK(!cyd_policy_parse_hhmm("ab:cd", &minutes));
    CHECK(!cyd_policy_parse_hhmm("", &minutes));
    CHECK(!cyd_policy_parse_hhmm(NULL, &minutes));
    char text[8];
    cyd_policy_format_hhmm(1320, text, sizeof(text));
    CHECK_STR(text, "22:00");
    cyd_policy_format_hhmm(450, text, sizeof(text));
    CHECK_STR(text, "07:30");
    cyd_policy_format_hhmm(0, text, sizeof(text));
    CHECK_STR(text, "00:00");
    cyd_policy_format_hhmm(1439, text, sizeof(text));
    CHECK_STR(text, "23:59");

    // Local minute from a UTC epoch with an offset; negative offsets floor into the same day.
    // 2024-01-01T00:30:00Z = 1704069000.
    CHECK_EQ_INT(cyd_policy_local_minute(1704069000u, 0), 30);
    CHECK_EQ_INT(cyd_policy_local_minute(1704069000u, 60), 90);
    CHECK_EQ_INT(cyd_policy_local_minute(1704069000u, -60), 23 * 60 + 30);
    CHECK_EQ_INT(cyd_policy_local_minute(1704069000u, -720), 12 * 60 + 30);
    // Epoch 0 boundaries with the extremes of the offset range.
    CHECK_EQ_INT(cyd_policy_local_minute(0u, -720), 720);
    CHECK_EQ_INT(cyd_policy_local_minute(0u, 840), 840);
    CHECK_EQ_INT(cyd_policy_local_minute(0u, CYD_POLICY_TZ_MIN), 720);
    // 23:30 UTC + 60 -> 00:30 next local day
    CHECK_EQ_INT(cyd_policy_local_minute(1704069000u + 23 * 3600u, 60), 30);

    // Quiet window: ordinary and wrap-past-midnight, end exclusive, empty window never quiet.
    CHECK(cyd_policy_in_quiet(1320, 420, 1320));
    CHECK(cyd_policy_in_quiet(1320, 420, 1439));
    CHECK(cyd_policy_in_quiet(1320, 420, 0));
    CHECK(cyd_policy_in_quiet(1320, 420, 419));
    CHECK(!cyd_policy_in_quiet(1320, 420, 420));
    CHECK(!cyd_policy_in_quiet(1320, 420, 1319));
    CHECK(!cyd_policy_in_quiet(1320, 420, 720));
    CHECK(cyd_policy_in_quiet(540, 1020, 600));
    CHECK(!cyd_policy_in_quiet(540, 1020, 1020));
    CHECK(!cyd_policy_in_quiet(540, 540, 600));

    // Theme override: needs a synced clock and theme_schedule; night during quiet, day otherwise.
    cyd_display_policy_t q = cyd_policy_default();
    q.quiet_enabled = true;
    q.quiet_from_min = 22 * 60;
    q.quiet_to_min = 7 * 60;
    q.theme_schedule = true;
    q.day_theme = CYD_THEME_PAPER;
    q.night_theme = CYD_THEME_CONTRAST;
    cyd_theme_t theme = CYD_THEME_SLATE;
    CHECK(cyd_policy_theme_override(&q, true, 23 * 60, &theme));
    CHECK_EQ_INT(theme, CYD_THEME_CONTRAST);
    CHECK(cyd_policy_theme_override(&q, true, 3 * 60, &theme));
    CHECK_EQ_INT(theme, CYD_THEME_CONTRAST);
    CHECK(cyd_policy_theme_override(&q, true, 12 * 60, &theme));
    CHECK_EQ_INT(theme, CYD_THEME_PAPER);
    CHECK(!cyd_policy_theme_override(&q, false, 23 * 60, &theme)); // clock not synced
    q.theme_schedule = false;
    CHECK(!cyd_policy_theme_override(&q, true, 23 * 60, &theme)); // schedule off
    // With quiet disabled and the schedule on, the day theme applies around the clock.
    q.theme_schedule = true;
    q.quiet_enabled = false;
    CHECK(cyd_policy_theme_override(&q, true, 23 * 60, &theme));
    CHECK_EQ_INT(theme, CYD_THEME_PAPER);
    CHECK(!cyd_policy_theme_override(NULL, true, 0, &theme));

    // Brightness: quiet brightness only inside the window with a synced clock, unless a prompt is
    // pending (an ask must never be hidden on a dark screen); the user's brightness otherwise.
    CHECK_EQ_INT(cyd_policy_brightness(&q, true, 23 * 60, 80, false), 80); // quiet disabled
    q.quiet_enabled = true;
    CHECK_EQ_INT(cyd_policy_brightness(&q, true, 23 * 60, 80, false), 10);
    CHECK_EQ_INT(cyd_policy_brightness(&q, true, 6 * 60, 80, false), 10);
    CHECK_EQ_INT(cyd_policy_brightness(&q, true, 7 * 60, 80, false), 80);
    CHECK_EQ_INT(cyd_policy_brightness(&q, true, 12 * 60, 80, false), 80);
    CHECK_EQ_INT(cyd_policy_brightness(&q, true, 23 * 60, 80, true), 80);  // prompt pending
    CHECK_EQ_INT(cyd_policy_brightness(&q, false, 23 * 60, 80, false), 80); // clock not synced
    CHECK_EQ_INT(cyd_policy_brightness(NULL, true, 23 * 60, 80, false), 80);
    CHECK_EQ_INT(cyd_policy_brightness(&q, true, 23 * 60, 0, false), 10);

    TEST_SUMMARY();
}
