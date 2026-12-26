// Pure display-policy rules: quiet hours (a local-time window that dims the backlight and can pick
// a night theme) and an optional day/night theme schedule. Header-only and LVGL-free so the host
// tests can exercise parsing, local-time windows, theme selection and the prompt-pending exception.
//
// Everything defaults to OFF: an unconfigured device behaves exactly as before (the user's
// brightness and the screen document's theme). The wall clock is SNTP UTC; `tz_offset_min` is the
// local offset applied to it (a fixed offset, so DST shifts the window by an hour twice a year
// unless the agent/HA updates it — documented in D22).
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "model.h"

#define CYD_POLICY_TZ_MIN (-720)
#define CYD_POLICY_TZ_MAX 840
#define CYD_POLICY_DAY_MINUTES 1440

typedef struct {
    int16_t tz_offset_min;     // local offset from UTC, -720..840
    bool quiet_enabled;
    uint16_t quiet_from_min;   // local minute of day 0..1439 (inclusive start)
    uint16_t quiet_to_min;     // local minute of day 0..1439 (exclusive end; may wrap past midnight)
    uint8_t quiet_brightness;  // backlight percent during quiet hours, 0..100
    bool theme_schedule;
    cyd_theme_t day_theme;
    cyd_theme_t night_theme;
} cyd_display_policy_t;

static inline cyd_display_policy_t cyd_policy_default(void) {
    cyd_display_policy_t p;
    memset(&p, 0, sizeof(p));
    p.tz_offset_min = 0;
    p.quiet_enabled = false;
    p.quiet_from_min = 22 * 60;
    p.quiet_to_min = 7 * 60;
    p.quiet_brightness = 10;
    p.theme_schedule = false;
    p.day_theme = CYD_THEME_SLATE;
    p.night_theme = CYD_THEME_CONTRAST;
    return p;
}

// "HH:MM" (00:00..23:59) -> minutes of day. Strict: 5 chars, digits, a colon, range.
static inline bool cyd_policy_parse_hhmm(const char *text, uint16_t *out) {
    if (text == NULL || out == NULL || strlen(text) != 5 || text[2] != ':') {
        return false;
    }
    for (int i = 0; i < 5; i++) {
        if (i == 2) continue;
        if (text[i] < '0' || text[i] > '9') return false;
    }
    const int hours = (text[0] - '0') * 10 + (text[1] - '0');
    const int minutes = (text[3] - '0') * 10 + (text[4] - '0');
    if (hours > 23 || minutes > 59) return false;
    *out = (uint16_t)(hours * 60 + minutes);
    return true;
}

static inline void cyd_policy_format_hhmm(uint16_t minutes, char *out, size_t cap) {
    if (out == NULL || cap == 0) return;
    if (minutes >= CYD_POLICY_DAY_MINUTES) minutes = 0;
    snprintf(out, cap, "%02u:%02u", (unsigned)(minutes / 60), (unsigned)(minutes % 60));
}

// Local minute of day for a UTC epoch, with a negative-offset-safe floor into [0, 1440).
static inline uint16_t cyd_policy_local_minute(uint32_t epoch, int16_t tz_offset_min) {
    int64_t local = (int64_t)epoch + (int64_t)tz_offset_min * 60;
    int64_t mod = local % 86400;
    if (mod < 0) mod += 86400;
    return (uint16_t)(mod / 60);
}

// True when `now_min` is inside [from, to), wrapping past midnight when from > to. An empty window
// (from == to) is never quiet.
static inline bool cyd_policy_in_quiet(uint16_t from, uint16_t to, uint16_t now_min) {
    if (from == to) return false;
    if (from < to) return now_min >= from && now_min < to;
    return now_min >= from || now_min < to;
}

// Theme override: active only with a synchronised clock and theme_schedule enabled. Night theme
// during quiet hours (when quiet is enabled), day theme otherwise.
static inline bool cyd_policy_theme_override(const cyd_display_policy_t *p, bool synced,
                                             uint16_t now_min, cyd_theme_t *out) {
    if (p == NULL || !p->theme_schedule || !synced) return false;
    const bool quiet =
        p->quiet_enabled && cyd_policy_in_quiet(p->quiet_from_min, p->quiet_to_min, now_min);
    if (out != NULL) {
        *out = quiet ? p->night_theme : p->day_theme;
    }
    return true;
}

// Effective backlight: quiet brightness during quiet hours, except while a prompt is pending so an
// `ask` is never hidden on a dark screen; the user's brightness otherwise (and without a clock).
static inline uint8_t cyd_policy_brightness(const cyd_display_policy_t *p, bool synced,
                                            uint16_t now_min, uint8_t user_brightness,
                                            bool prompt_pending) {
    if (p == NULL || !synced || !p->quiet_enabled || prompt_pending) return user_brightness;
    if (!cyd_policy_in_quiet(p->quiet_from_min, p->quiet_to_min, now_min)) return user_brightness;
    return p->quiet_brightness <= 100 ? p->quiet_brightness : 100;
}
