// Design tokens for the three runtime presets (M10).
//
// Pure data and inline lookups only: the host tests link this header, so it must not depend on LVGL.
// ui.c maps these tokens onto static LVGL styles; an agent still cannot supply a colour or a
// coordinate (I2) — it selects one of these three presets by name.
#pragma once

#include <stdint.h>

#include "model.h"

typedef struct {
    uint32_t bg;
    uint32_t surface;
    uint32_t surface_alt;
    uint32_t border;
    uint32_t text;
    uint32_t text_muted;
    uint32_t accent;
    uint32_t on_accent;
    uint32_t ok;
    uint32_t warn;
    uint32_t err;
    uint32_t muted;

    int radius;
    int row_height;
    int row_gap;
    int outer_pad;
    int strip_height;
    int border_width;
    int min_target;
    int stepper_button;
    int pill_width;
    int pill_height;
    int knob_size;
    int value_font_px; // 20 (Slate/Paper) or 28 (Contrast)
} cyd_ui_tokens_t;

static inline const cyd_ui_tokens_t *cyd_ui_tokens(cyd_theme_t theme) {
    static const cyd_ui_tokens_t tokens[3] = {
        [CYD_THEME_SLATE] =
            {
                .bg = 0x0b0f14,        .surface = 0x141b23,
                .surface_alt = 0x1a232c, .border = 0x2a3946,
                .text = 0xe6edf3,      .text_muted = 0x8b9bab,
                .accent = 0x22d3ee,    .on_accent = 0x06232a,
                .ok = 0x22c55e,        .warn = 0xf59e0b,
                .err = 0xef4444,       .muted = 0x5b6b7a,
                .radius = 12,          .row_height = 36,
                .row_gap = 6,          .outer_pad = 8,
                .strip_height = 22,    .border_width = 1,
                .min_target = 32,      .stepper_button = 28,
                .pill_width = 64,      .pill_height = 22,
                .knob_size = 16,       .value_font_px = 20,
            },
        [CYD_THEME_PAPER] =
            {
                .bg = 0xf3f3ee,        .surface = 0xffffff,
                .surface_alt = 0xf7f7f2, .border = 0xe5e5db,
                .text = 0x1d1d1a,      .text_muted = 0x6b6b62,
                .accent = 0x4f46e5,    .on_accent = 0xffffff,
                .ok = 0x16a34a,        .warn = 0xd97706,
                .err = 0xdc2626,       .muted = 0xa3a39a,
                .radius = 14,          .row_height = 36,
                .row_gap = 6,          .outer_pad = 8,
                .strip_height = 22,    .border_width = 1,
                .min_target = 32,      .stepper_button = 28,
                .pill_width = 64,      .pill_height = 22,
                .knob_size = 16,       .value_font_px = 20,
            },
        [CYD_THEME_CONTRAST] =
            {
                .bg = 0x000000,        .surface = 0x0c0c0c,
                .surface_alt = 0x161616, .border = 0x3d3d3d,
                .text = 0xffffff,      .text_muted = 0xcfcfcf,
                .accent = 0xffd166,    .on_accent = 0x000000,
                .ok = 0x22c55e,        .warn = 0xffb020,
                .err = 0xff5c5c,       .muted = 0x9ca3af,
                .radius = 10,          .row_height = 44,
                .row_gap = 8,          .outer_pad = 8,
                .strip_height = 24,    .border_width = 2,
                .min_target = 44,      .stepper_button = 34,
                .pill_width = 72,      .pill_height = 28,
                .knob_size = 22,       .value_font_px = 28,
            },
    };
    if (theme < CYD_THEME_SLATE || theme > CYD_THEME_CONTRAST) {
        theme = CYD_THEME_SLATE;
    }
    return &tokens[theme];
}

static inline uint32_t cyd_ui_tone_color(cyd_theme_t theme, cyd_tone_t tone) {
    const cyd_ui_tokens_t *tokens = cyd_ui_tokens(theme);
    switch (tone) {
        case CYD_TONE_OK:
            return tokens->ok;
        case CYD_TONE_WARN:
            return tokens->warn;
        case CYD_TONE_ERR:
            return tokens->err;
        case CYD_TONE_MUTED:
            return tokens->muted;
        case CYD_TONE_DEFAULT:
        default:
            return tokens->text;
    }
}
