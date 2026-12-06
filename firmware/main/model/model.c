#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "model";

static cyd_screen_t s_screen;
static SemaphoreHandle_t s_lock;
static uint32_t s_struct_gen;

static void lock(void) {
    if (s_lock != NULL) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void unlock(void) {
    if (s_lock != NULL) {
        xSemaphoreGive(s_lock);
    }
}

static void copy_str(char *dst, size_t cap, const char *src) {
    if (cap == 0) {
        return;
    }
    strncpy(dst, src, cap - 1);
    dst[cap - 1] = '\0';
}

void cyd_model_init(void) {
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }
    memset(&s_screen, 0, sizeof(s_screen));
    s_screen.rev = 0;
    s_struct_gen = 0;
}

const char *cyd_tone_name(cyd_tone_t tone) {
    switch (tone) {
        case CYD_TONE_OK:
            return "ok";
        case CYD_TONE_WARN:
            return "warn";
        case CYD_TONE_ERR:
            return "err";
        case CYD_TONE_MUTED:
            return "muted";
        case CYD_TONE_DEFAULT:
        default:
            return "default";
    }
}

cyd_tone_t cyd_tone_parse(const char *text) {
    if (text == NULL) {
        return CYD_TONE_DEFAULT;
    }
    if (strcmp(text, "ok") == 0) return CYD_TONE_OK;
    if (strcmp(text, "warn") == 0) return CYD_TONE_WARN;
    if (strcmp(text, "err") == 0) return CYD_TONE_ERR;
    if (strcmp(text, "muted") == 0) return CYD_TONE_MUTED;
    return CYD_TONE_DEFAULT;
}

const char *cyd_theme_name(cyd_theme_t theme) {
    switch (theme) {
        case CYD_THEME_PAPER:
            return "paper";
        case CYD_THEME_CONTRAST:
            return "contrast";
        case CYD_THEME_SLATE:
        default:
            return "slate";
    }
}

cyd_theme_t cyd_theme_parse(const char *text) {
    if (text == NULL) {
        return CYD_THEME_SLATE;
    }
    if (strcmp(text, "paper") == 0) return CYD_THEME_PAPER;
    if (strcmp(text, "contrast") == 0) return CYD_THEME_CONTRAST;
    return CYD_THEME_SLATE;
}

void cyd_model_snapshot(cyd_screen_t *out) {
    lock();
    *out = s_screen;
    unlock();
}

uint32_t cyd_model_rev(void) {
    lock();
    const uint32_t rev = s_screen.rev;
    unlock();
    return rev;
}

uint32_t cyd_model_struct_gen(void) {
    lock();
    const uint32_t gen = s_struct_gen;
    unlock();
    return gen;
}

// The current theme only. A compiled screen (welcome/ready) keeps the human's chosen preset without
// copying the whole ~2 KB cyd_screen_t onto the caller's stack (main task is 6144 bytes).
cyd_theme_t cyd_model_theme(void) {
    lock();
    const cyd_theme_t theme = s_screen.theme;
    unlock();
    return theme;
}

void cyd_model_set(const cyd_screen_t *screen) {
    lock();
    // rev is monotonic across screen_set and compiled screens: the incoming struct's rev is 0 and
    // must not reset the cursor clients already hold.
    const uint32_t rev = s_screen.rev + 1;
    s_screen = *screen;
    s_screen.rev = rev;
    s_struct_gen++;
    unlock();
}

esp_err_t cyd_model_set_json(const char *json, size_t len, char *err, size_t err_cap) {
    static cyd_screen_t parsed; // one writer at a time; guarded by s_lock below
    lock();
    const esp_err_t result = cyd_model_parse_json(json, len, &parsed, err, err_cap);
    if (result == ESP_OK) {
        parsed.rev = s_screen.rev + 1;
        s_screen = parsed;
        s_struct_gen++;
        ESP_LOGI(TAG, "screen set: title=\"%s\" rows=%d rev=%lu", s_screen.title, s_screen.row_count,
                 (unsigned long)s_screen.rev);
    }
    unlock();
    return result;
}

bool cyd_model_find_row(const char *id, cyd_row_t *out) {
    bool found = false;
    lock();
    for (int i = 0; i < s_screen.row_count; i++) {
        if (strcmp(s_screen.rows[i].id, id) == 0) {
            *out = s_screen.rows[i];
            found = true;
            break;
        }
    }
    unlock();
    return found;
}

bool cyd_model_patch_row(const char *id, const cyd_row_patch_t *patch, char *err, size_t err_cap) {
    bool ok = false;
    lock();
    for (int i = 0; i < s_screen.row_count; i++) {
        cyd_row_t *row = &s_screen.rows[i];
        if (strcmp(row->id, id) != 0) {
            continue;
        }
        bool changed = false;
        if (patch->has_value) {
            if (row->type == CYD_ROW_STEPPER) {
                double number = 0;
                char *end = NULL;
                number = strtod(patch->value, &end);
                if (end == patch->value || *end != '\0') {
                    snprintf(err, err_cap, "value must be a number for a stepper row");
                    break;
                }
                int32_t milli = (int32_t)(number * 1000.0 + (number < 0 ? -0.5 : 0.5));
                if (milli < row->min_m) milli = row->min_m;
                if (milli > row->max_m) milli = row->max_m;
                if (milli != row->value_m) {
                    row->value_m = milli;
                    changed = true;
                }
            } else if (strcmp(row->value, patch->value) != 0) {
                copy_str(row->value, sizeof(row->value), patch->value);
                changed = true;
            }
        }
        if (patch->has_on && row->on != patch->on) {
            row->on = patch->on;
            changed = true;
        }
        if (patch->has_tone && row->tone != patch->tone) {
            row->tone = patch->tone;
            changed = true;
        }
        if (patch->has_label && strcmp(row->label, patch->label) != 0) {
            copy_str(row->label, sizeof(row->label), patch->label);
            changed = true;
        }
        // rev is a state revision, not a write counter: polling the same value must not churn it.
        if (changed) {
            s_screen.rev++;
        }
        ok = true;
        break;
    }
    unlock();
    if (!ok && err != NULL && err[0] == '\0') {
        snprintf(err, err_cap, "unknown row id \"%s\"", id);
    }
    return ok;
}

bool cyd_model_set_row_value(const char *id, const char *value, cyd_tone_t tone) {
    cyd_row_patch_t patch = {.has_value = true, .has_tone = true, .tone = tone};
    copy_str(patch.value, sizeof(patch.value), value);
    char err[64] = {0};
    return cyd_model_patch_row(id, &patch, err, sizeof(err));
}

bool cyd_model_set_row_on(const char *id, bool on) {
    cyd_row_patch_t patch = {.has_on = true, .on = on};
    char err[64] = {0};
    return cyd_model_patch_row(id, &patch, err, sizeof(err));
}

bool cyd_model_to_json(char *out, size_t cap) {
    lock();
    const bool ok = cyd_model_write_json(&s_screen, out, cap);
    unlock();
    return ok;
}
