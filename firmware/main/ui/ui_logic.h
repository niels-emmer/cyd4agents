// Pure layout/value helpers for the dashboard row renderers.
//
// Header-only and LVGL-free so `tests/test_ui_logic.c` can exercise the clamping, modal geometry,
// scene-bar splitting, message ellipsis and timestamp rules on the host without a display. `ui.c`
// maps these results onto widgets; the agent still cannot supply pixels or coordinates (I2).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// --- climate / thermostat -----------------------------------------------------

// Clamp a milli value into [min_m, max_m] and snap it to the step grid anchored at min_m. The panel
// only shows whole/0.5 degrees, so a raw HA value between steps is rounded to the nearest step.
static inline int32_t cyd_ui_clamp_milli(int32_t value_m, int32_t min_m, int32_t max_m,
                                         int32_t step_m) {
    if (max_m < min_m) {
        const int32_t swap = min_m;
        min_m = max_m;
        max_m = swap;
    }
    if (value_m < min_m) value_m = min_m;
    if (value_m > max_m) value_m = max_m;
    if (step_m <= 0) {
        return value_m;
    }
    const int32_t offset = value_m - min_m;
    const int32_t steps = (offset + step_m / 2) / step_m; // offset is non-negative here
    value_m = min_m + steps * step_m;
    if (value_m < min_m) value_m = min_m;
    if (value_m > max_m) value_m = max_m;
    return value_m;
}

// One minus/plus press, clamped to the row's range and grid.
static inline int32_t cyd_ui_step_milli(int32_t value_m, int direction, int32_t min_m,
                                        int32_t max_m, int32_t step_m) {
    const int32_t delta = step_m > 0 ? step_m : 0;
    const int32_t next = value_m + (direction >= 0 ? delta : -delta);
    return cyd_ui_clamp_milli(next, min_m, max_m, step_m);
}

// Write a milli value as a trimmed decimal ("22", "21.5", "-3.25"). No float printf on the device.
static inline void cyd_ui_format_milli(int32_t milli, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return;
    }
    const int32_t abs_value = milli < 0 ? -milli : milli;
    const int32_t whole = abs_value / 1000;
    int32_t fraction = abs_value % 1000;
    char frac[4] = "";
    if (fraction != 0) {
        frac[0] = (char)('0' + (fraction / 100));
        frac[1] = (char)('0' + ((fraction / 10) % 10));
        frac[2] = (char)('0' + (fraction % 10));
        frac[3] = '\0';
        for (int i = 2; i >= 0 && frac[i] == '0'; i--) {
            frac[i] = '\0';
        }
    }
    snprintf(out, cap, "%s%ld%s%s", milli < 0 ? "-" : "", (long)whole,
             frac[0] != '\0' ? "." : "", frac);
}

// --- modal geometry -----------------------------------------------------------

typedef struct {
    int x;
    int y;
    int w;
    int h;
} cyd_ui_rect_t;

// A card inset by `margin_x`/`margin_y`, clamped so it never leaves the panel.
static inline cyd_ui_rect_t cyd_ui_modal_card(int screen_w, int screen_h, int margin_x,
                                              int margin_y) {
    cyd_ui_rect_t rect;
    if (margin_x < 0) margin_x = 0;
    if (margin_y < 0) margin_y = 0;
    rect.x = margin_x;
    rect.y = margin_y;
    rect.w = screen_w - 2 * margin_x;
    rect.h = screen_h - 2 * margin_y;
    if (rect.w < 0) rect.w = 0;
    if (rect.h < 0) rect.h = 0;
    return rect;
}

// --- scene bar ----------------------------------------------------------------

// Equal-width slot `index` of `count` inside `total_w`, leaving `gap` between neighbours. Any
// rounding remainder is spread over the first slots so the bar always fills the row exactly.
static inline void cyd_ui_scene_slot(int total_w, int count, int gap, int index, int *out_x,
                                     int *out_w) {
    if (out_x != NULL) *out_x = 0;
    if (out_w != NULL) *out_w = 0;
    if (count <= 0) {
        return;
    }
    if (index < 0) index = 0;
    if (index >= count) index = count - 1;
    int usable = total_w - gap * (count - 1);
    if (usable < 0) usable = 0;
    const int each = usable / count;
    const int remainder = usable - each * count;
    int x = 0;
    for (int i = 0; i < count; i++) {
        const int w = each + (i < remainder ? 1 : 0);
        if (i == index) {
            if (out_x != NULL) *out_x = x;
            if (out_w != NULL) *out_w = w;
            return;
        }
        x += w + gap;
    }
}

// --- message ------------------------------------------------------------------

// Lines a message occupies when wrapped at `chars_per_line`, capped at `max_lines`.
static inline int cyd_ui_message_lines(int text_len, int chars_per_line, int max_lines) {
    if (text_len <= 0 || chars_per_line <= 0 || max_lines <= 0) {
        return 0;
    }
    int lines = (text_len + chars_per_line - 1) / chars_per_line;
    if (lines > max_lines) {
        lines = max_lines;
    }
    return lines;
}

// True when the text does not fit in `max_lines` at `chars_per_line` and needs an ellipsis.
static inline bool cyd_ui_message_needs_ellipsis(int text_len, int chars_per_line, int max_lines) {
    if (text_len <= 0) {
        return false;
    }
    if (chars_per_line <= 0 || max_lines <= 0) {
        return true;
    }
    return text_len > chars_per_line * max_lines;
}

// --- message timestamp --------------------------------------------------------

// Formats a Unix epoch as "YYYY-MM-DD HH:MM UTC"; 0 (unset / clock not synced) writes an empty
// string. Pure civil-date conversion (no localtime/TZ dependency), so host tests are deterministic.
static inline void cyd_ui_format_timestamp(uint32_t epoch, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return;
    }
    if (epoch == 0) {
        out[0] = '\0';
        return;
    }
    const uint32_t days = epoch / 86400u;
    const uint32_t secs = epoch % 86400u;
    // Howard Hinnant's civil_from_days, shifted to the 0000-03-01 era.
    const int64_t z = (int64_t)days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = (uint32_t)(z - era * 146097);
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t y = (int64_t)yoe + era * 400;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp = (5 * doy + 2) / 153;
    const uint32_t day = doy - (153 * mp + 2) / 5 + 1;
    const uint32_t month = mp < 10 ? mp + 3 : mp - 9;
    const int64_t year = y + (month <= 2 ? 1 : 0);
    snprintf(out, cap, "%04ld-%02u-%02u %02u:%02u UTC", (long)year, (unsigned)month,
             (unsigned)day, (unsigned)(secs / 3600u), (unsigned)((secs % 3600u) / 60u));
}

// --- timer / clock text -------------------------------------------------------

// Countdown as "M:SS" (minutes can exceed 59), or "H:MM:SS" from an hour; 0 writes "0:00". The
// caller rounds the remainder up so a running countdown reads 0:01 until it truly reaches zero.
static inline void cyd_ui_format_countdown(uint32_t seconds, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return;
    }
    if (seconds >= 3600u) {
        snprintf(out, cap, "%lu:%02lu:%02lu", (unsigned long)(seconds / 3600u),
                 (unsigned long)((seconds % 3600u) / 60u), (unsigned long)(seconds % 60u));
    } else {
        snprintf(out, cap, "%lu:%02lu", (unsigned long)(seconds / 60u),
                 (unsigned long)(seconds % 60u));
    }
}

// --- clock --------------------------------------------------------------------

// Local HH:MM from a local Unix epoch; 0 (clock unsynced) writes "--:--" rather than a made-up time.
static inline void cyd_ui_format_hhmm(uint32_t local_epoch, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return;
    }
    if (local_epoch == 0) {
        snprintf(out, cap, "--:--");
        return;
    }
    const uint32_t secs = local_epoch % 86400u;
    snprintf(out, cap, "%02u:%02u", (unsigned)(secs / 3600u), (unsigned)((secs % 3600u) / 60u));
}

// Short local date "Sat 26 Dec" from a local Unix epoch; "" when 0 (clock unsynced).
static inline void cyd_ui_format_clock_date(uint32_t local_epoch, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (local_epoch == 0) {
        return;
    }
    const uint32_t days = local_epoch / 86400u;
    // Howard Hinnant's civil_from_days, shifted to the 0000-03-01 era.
    const int64_t z = (int64_t)days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = (uint32_t)(z - era * 146097);
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t y = (int64_t)yoe + era * 400;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp = (5 * doy + 2) / 153;
    const uint32_t day = doy - (153 * mp + 2) / 5 + 1;
    const uint32_t month = mp < 10 ? mp + 3 : mp - 9;
    (void)y;
    // 1970-01-01 was a Thursday (index 4 with Sunday = 0).
    const uint32_t wd = (days + 4u) % 7u;
    static const char *const weekdays[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
    static const char *const months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    snprintf(out, cap, "%s %u %s", weekdays[wd], (unsigned)day, months[month - 1]);
}

// Footer date-time: "dd-mmm-yy hh:mm am/pm" (for example "26-Dec-26 01:51 pm") from a local Unix
// epoch; "" when 0 (clock unsynced).
static inline void cyd_ui_format_footer_datetime(uint32_t local_epoch, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return;
    }
    out[0] = '\0';
    if (local_epoch == 0) {
        return;
    }
    const uint32_t days = local_epoch / 86400u;
    const uint32_t secs = local_epoch % 86400u;
    // Howard Hinnant's civil_from_days, shifted to the 0000-03-01 era.
    const int64_t z = (int64_t)days + 719468;
    const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
    const uint32_t doe = (uint32_t)(z - era * 146097);
    const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const int64_t y = (int64_t)yoe + era * 400;
    const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const uint32_t mp = (5 * doy + 2) / 153;
    const uint32_t day = doy - (153 * mp + 2) / 5 + 1;
    const uint32_t month = mp < 10 ? mp + 3 : mp - 9;
    const int64_t year = y + (month <= 2 ? 1 : 0);
    static const char *const months[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                           "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
    const uint32_t hour24 = secs / 3600u;
    uint32_t hour12 = hour24 % 12u;
    if (hour12 == 0) hour12 = 12;
    const char *ampm = hour24 < 12u ? "am" : "pm";
    snprintf(out, cap, "%02u-%s-%02u %02u:%02u %s", (unsigned)day, months[month - 1],
             (unsigned)(year % 100), (unsigned)hour12, (unsigned)((secs % 3600u) / 60u), ampm);
}

// --- status modal -------------------------------------------------------------

// "3d 2h 5m", "2h 5m", "5m 9s" or "9s": a compact uptime with no day/hour padding.
static inline void cyd_ui_format_uptime(uint32_t seconds, char *out, size_t cap) {
    if (out == NULL || cap == 0) {
        return;
    }
    const uint32_t days = seconds / 86400u;
    const uint32_t hours = (seconds % 86400u) / 3600u;
    const uint32_t minutes = (seconds % 3600u) / 60u;
    const uint32_t secs = seconds % 60u;
    if (days > 0) {
        snprintf(out, cap, "%lud %luh %lum", (unsigned long)days, (unsigned long)hours,
                 (unsigned long)minutes);
    } else if (hours > 0) {
        snprintf(out, cap, "%luh %lum", (unsigned long)hours, (unsigned long)minutes);
    } else if (minutes > 0) {
        snprintf(out, cap, "%lum %lus", (unsigned long)minutes, (unsigned long)secs);
    } else {
        snprintf(out, cap, "%lus", (unsigned long)secs);
    }
}
