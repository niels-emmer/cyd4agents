#include "model.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "clock.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "model";

static cyd_screen_t s_screen;
static SemaphoreHandle_t s_lock;
static uint32_t s_struct_gen;

// The write path's scratch copy. It is one full ~5.8 KB screen, needed only while screen_set or
// screen_edit parses a document, so it is a checked heap block held under the model lock and freed
// before the call returns — not a permanent .bss slot. Allocation failure is mapped to
// ESP_ERR_NO_MEM and leaves the live screen untouched; the transports' heavy-tool heap guard is
// what normally turns pressure into a structured 503 before this point. The host-test build forces
// the failure branch so it can be asserted without hardware.
#if defined(CYD_MODEL_TEST_ALLOC_FAIL)
static cyd_screen_t *scratch_alloc(void) {
    return NULL;
}
#else
static cyd_screen_t *scratch_alloc(void) {
    return malloc(sizeof(cyd_screen_t));
}
#endif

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

static bool text_equal(const char *a, const char *b) {
    return strcmp(a, b) == 0;
}

static const cyd_row_t *find_row_const(const cyd_screen_t *screen, const char *id) {
    if (screen == NULL) {
        return NULL;
    }
    for (int i = 0; i < screen->row_count; i++) {
        if (strcmp(screen->rows[i].id, id) == 0) {
            return &screen->rows[i];
        }
    }
    return NULL;
}

static bool message_content_equal(const cyd_row_t *a, const cyd_row_t *b) {
    return a->type == CYD_ROW_MESSAGE && b->type == CYD_ROW_MESSAGE &&
           text_equal(a->message.sender, b->message.sender) &&
           text_equal(a->message.text, b->message.text) && text_equal(a->value, b->value);
}

// Device-owned timestamp rule: keep an existing message's timestamp while its content is unchanged
// (so a screen_get round-trip or an idempotent re-post stays a no-op), and stamp `now` when the
// content is new/changed and the wall clock is synced. With no clock (offline boot restore), the
// parsed value is preserved so a cached timestamp survives the reboot.
static void stamp_message_timestamps(cyd_screen_t *next, const cyd_screen_t *prev) {
    const uint32_t now = cyd_clock_epoch();
    for (int i = 0; i < next->row_count; i++) {
        cyd_row_t *row = &next->rows[i];
        if (row->type != CYD_ROW_MESSAGE) {
            continue;
        }
        const cyd_row_t *old = find_row_const(prev, row->id);
        if (old != NULL && message_content_equal(old, row)) {
            if (old->message.ts != 0) {
                row->message.ts = old->message.ts;
            }
        } else if (now != 0) {
            row->message.ts = now;
        }
    }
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

int cyd_model_row_count(void) {
    lock();
    const int count = s_screen.row_count;
    unlock();
    return count;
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
    // Compiled screens carry no device timestamps: a message row here keeps its struct value (0).
    s_screen = *screen;
    s_screen.rev = rev;
    s_struct_gen++;
    unlock();
}

esp_err_t cyd_model_set_json(const char *json, size_t len, char *err, size_t err_cap) {
    lock();
    cyd_screen_t *scratch = scratch_alloc();
    if (scratch == NULL) {
        unlock();
        if (err != NULL && err_cap > 0) {
            snprintf(err, err_cap, "insufficient memory (screen copy)");
        }
        return ESP_ERR_NO_MEM;
    }
    const esp_err_t result = cyd_model_parse_json(json, len, scratch, err, err_cap);
    if (result == ESP_OK) {
        stamp_message_timestamps(scratch, &s_screen);
        // screen_set is idempotent: re-posting the document already held (rev ignored) is not a
        // state change, so it must not bump rev or force the UI to rebuild.
        if (cyd_model_screen_equal(scratch, &s_screen)) {
            unlock();
            free(scratch);
            return ESP_OK;
        }
        scratch->rev = s_screen.rev + 1;
        s_screen = *scratch;
        s_struct_gen++;
        ESP_LOGI(TAG, "screen set: title=\"%s\" rows=%d rev=%lu", s_screen.title, s_screen.row_count,
                 (unsigned long)s_screen.rev);
    }
    unlock();
    free(scratch);
    return result;
}

esp_err_t cyd_model_edit_json(const char *json, size_t len, char *err, size_t err_cap) {
    lock();
    cyd_screen_t *scratch = scratch_alloc();
    if (scratch == NULL) {
        unlock();
        if (err != NULL && err_cap > 0) {
            snprintf(err, err_cap, "insufficient memory (screen copy)");
        }
        return ESP_ERR_NO_MEM;
    }
    *scratch = s_screen;
    const esp_err_t result = cyd_model_apply_edit(scratch, json, len, err, err_cap);
    if (result == ESP_OK) {
        stamp_message_timestamps(scratch, &s_screen);
        // An edit that changes nothing (an identical title, a re-set row) is a no-op: no rev bump, no
        // struct generation bump, so the UI does not rebuild and nothing is re-persisted.
        if (cyd_model_screen_equal(scratch, &s_screen)) {
            unlock();
            free(scratch);
            return ESP_OK;
        }
        scratch->rev = s_screen.rev + 1;
        s_screen = *scratch;
        s_struct_gen++;
        ESP_LOGI(TAG, "screen edit: title=\"%s\" rows=%d rev=%lu", s_screen.title, s_screen.row_count,
                 (unsigned long)s_screen.rev);
    }
    unlock();
    free(scratch);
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
        if ((row->type == CYD_ROW_TIMER || row->type == CYD_ROW_CLOCK) &&
            (patch->has_value || patch->has_tone || patch->has_on)) {
            // A timer carries label and seconds, a clock label and showDate; value/tone are rejected
            // by the parser and never written back, so patching them would silently diverge from
            // the document.
            snprintf(err, err_cap, "%s row accepts label only",
                     row->type == CYD_ROW_TIMER ? "timer" : "clock");
            break;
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
            } else if (row->type == CYD_ROW_MESSAGE) {
                // `value` is the message text alias: patch the canonical `text` field so screen_get
                // and the cached screen carry it, and re-stamp the new message (0 when unsynced).
                if (strcmp(row->message.text, patch->value) != 0) {
                    copy_str(row->message.text, sizeof(row->message.text), patch->value);
                    changed = true;
                    row->message.ts = cyd_clock_epoch();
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

static bool action_equal(const cyd_action_t *a, const cyd_action_t *b) {
    return a->kind == b->kind && text_equal(a->domain, b->domain) &&
           text_equal(a->service, b->service) && text_equal(a->entity, b->entity) &&
           text_equal(a->event, b->event) && text_equal(a->data, b->data);
}

static bool scene_item_equal(const cyd_scene_item_t *a, const cyd_scene_item_t *b) {
    return text_equal(a->label, b->label) && text_equal(a->entity, b->entity);
}

static bool multi_item_equal(const cyd_multi_item_t *a, const cyd_multi_item_t *b) {
    return text_equal(a->label, b->label) && text_equal(a->value, b->value) &&
           text_equal(a->unit, b->unit) && text_equal(a->entity, b->entity) &&
           text_equal(a->attr, b->attr) && a->tone == b->tone;
}

static bool row_payload_equal(const cyd_row_t *a, const cyd_row_t *b) {
    if (a->item_count != b->item_count) {
        return false;
    }
    switch (a->type) {
        case CYD_ROW_ACTION:
            return action_equal(&a->action, &b->action);
        case CYD_ROW_CLIMATE:
            return a->climate.current_value_m == b->climate.current_value_m &&
                   a->climate.target_value_m == b->climate.target_value_m &&
                   text_equal(a->climate.current_unit, b->climate.current_unit);
        case CYD_ROW_MULTI_STATUS:
            for (int i = 0; i < a->item_count; i++) {
                if (!multi_item_equal(&a->multi_items[i], &b->multi_items[i])) {
                    return false;
                }
            }
            return true;
        case CYD_ROW_SCENE_BAR:
            for (int i = 0; i < a->item_count; i++) {
                if (!scene_item_equal(&a->scene_items[i], &b->scene_items[i])) {
                    return false;
                }
            }
            return true;
        case CYD_ROW_MESSAGE:
            return text_equal(a->message.sender, b->message.sender) &&
                   text_equal(a->message.text, b->message.text);
        case CYD_ROW_ENTITY:
            for (int i = 0; i < a->item_count && i < CYD_ENTITY_OPTIONS_MAX; i++) {
                if (!text_equal(a->entity_options[i].label, b->entity_options[i].label)) {
                    return false;
                }
            }
            return true;
        case CYD_ROW_TIMER:
            // Only the configured duration is document content; running state is RAM-only, so a
            // screen_set during a running timer stays a no-op.
            return a->timer.seconds == b->timer.seconds;
        case CYD_ROW_CLOCK:
            return a->clock.show_date == b->clock.show_date;
        default:
            return true;
    }
}

static bool row_equal(const cyd_row_t *a, const cyd_row_t *b) {
    return a->type == b->type && text_equal(a->id, b->id) && text_equal(a->label, b->label) &&
           text_equal(a->value, b->value) && text_equal(a->unit, b->unit) && a->tone == b->tone &&
           text_equal(a->entity, b->entity) && text_equal(a->attr, b->attr) && a->on == b->on &&
           a->value_m == b->value_m && a->min_m == b->min_m && a->max_m == b->max_m &&
           a->step_m == b->step_m && text_equal(a->service, b->service) &&
           text_equal(a->field, b->field) && row_payload_equal(a, b);
}

bool cyd_model_screen_equal(const cyd_screen_t *a, const cyd_screen_t *b) {
    if (a == NULL || b == NULL) {
        return a == b;
    }
    // rev is deliberately ignored: it is device-owned metadata, not screen content.
    if (a->row_count != b->row_count || a->theme != b->theme ||
        !text_equal(a->title, b->title)) {
        return false;
    }
    for (int i = 0; i < a->row_count; i++) {
        if (!row_equal(&a->rows[i], &b->rows[i])) {
            return false;
        }
    }
    return true;
}

bool cyd_model_set_row_climate(const char *id, int32_t current_m, const char *current_unit,
                               int32_t target_m, const char *unit, int32_t min_m, int32_t max_m,
                               int32_t step_m) {
    bool ok = false;
    lock();
    for (int i = 0; i < s_screen.row_count; i++) {
        cyd_row_t *row = &s_screen.rows[i];
        if (row->type != CYD_ROW_CLIMATE || strcmp(row->id, id) != 0) {
            continue;
        }
        bool changed = false;
        if (row->climate.current_value_m != current_m) {
            row->climate.current_value_m = current_m;
            changed = true;
        }
        if (row->climate.target_value_m != target_m) {
            row->climate.target_value_m = target_m;
            changed = true;
        }
        if (current_unit != NULL && strcmp(row->climate.current_unit, current_unit) != 0) {
            copy_str(row->climate.current_unit, sizeof(row->climate.current_unit), current_unit);
            changed = true;
        }
        if (unit != NULL && strcmp(row->unit, unit) != 0) {
            copy_str(row->unit, sizeof(row->unit), unit);
            changed = true;
        }
        if (row->min_m != min_m) {
            row->min_m = min_m;
            changed = true;
        }
        if (row->max_m != max_m) {
            row->max_m = max_m;
            changed = true;
        }
        if (row->step_m != step_m) {
            row->step_m = step_m;
            changed = true;
        }
        if (changed) {
            s_screen.rev++;
        }
        ok = changed;
        break;
    }
    unlock();
    return ok;
}

bool cyd_model_set_row_item_value(const char *id, int item_index, const char *value) {
    bool changed = false;
    lock();
    for (int i = 0; i < s_screen.row_count; i++) {
        cyd_row_t *row = &s_screen.rows[i];
        if (row->type != CYD_ROW_MULTI_STATUS || strcmp(row->id, id) != 0) {
            continue;
        }
        if (item_index >= 0 && item_index < row->item_count && value != NULL &&
            strcmp(row->multi_items[item_index].value, value) != 0) {
            copy_str(row->multi_items[item_index].value,
                     sizeof(row->multi_items[item_index].value), value);
            s_screen.rev++;
            changed = true;
        }
        break;
    }
    unlock();
    return changed;
}

bool cyd_model_set_row_entity(const char *id, const char *value, int32_t value_m, cyd_tone_t tone,
                              bool on) {
    bool changed = false;
    lock();
    for (int i = 0; i < s_screen.row_count; i++) {
        cyd_row_t *row = &s_screen.rows[i];
        if (row->type != CYD_ROW_ENTITY || strcmp(row->id, id) != 0) {
            continue;
        }
        if (value != NULL && strcmp(row->value, value) != 0) {
            copy_str(row->value, sizeof(row->value), value);
            changed = true;
        }
        if (row->value_m != value_m) {
            row->value_m = value_m;
            changed = true;
        }
        if (row->tone != tone) {
            row->tone = tone;
            changed = true;
        }
        if (row->on != on) {
            row->on = on;
            changed = true;
        }
        if (changed) {
            s_screen.rev++;
        }
        break;
    }
    unlock();
    return changed;
}

bool cyd_model_to_json(char *out, size_t cap) {
    lock();
    const bool ok = cyd_model_write_json(&s_screen, out, cap);
    unlock();
    return ok;
}

uint32_t cyd_model_timer_remaining_ms(const cyd_row_t *row, uint32_t now_ms) {
    if (row == NULL || row->type != CYD_ROW_TIMER) {
        return 0;
    }
    switch (row->timer.state) {
        case CYD_TIMER_RUNNING: {
            // Signed difference so the wrap of the monotonic ms clock cannot invent time.
            const int32_t left = (int32_t)(row->timer.deadline_ms - now_ms);
            return left > 0 ? (uint32_t)left : 0;
        }
        case CYD_TIMER_DONE:
            return 0;
        case CYD_TIMER_IDLE:
        case CYD_TIMER_PAUSED:
        default:
            return row->timer.remaining_ms;
    }
}

bool cyd_model_timer_control(const char *id, cyd_timer_op_t op, uint32_t now_ms, bool *changed_out) {
    bool found = false;
    bool moved = false;
    lock();
    for (int i = 0; i < s_screen.row_count; i++) {
        cyd_row_t *row = &s_screen.rows[i];
        if (row->type != CYD_ROW_TIMER || strcmp(row->id, id) != 0) {
            continue;
        }
        found = true;
        cyd_timer_t *timer = &row->timer;
        const uint32_t full_ms = timer->seconds * 1000u;
        bool changed = false;
        switch (op) {
            case CYD_TIMER_OP_START: {
                if (timer->state == CYD_TIMER_RUNNING) {
                    break;
                }
                if (timer->state != CYD_TIMER_PAUSED || timer->remaining_ms == 0) {
                    timer->remaining_ms = full_ms;
                }
                timer->state = CYD_TIMER_RUNNING;
                timer->deadline_ms = now_ms + timer->remaining_ms;
                changed = true;
                break;
            }
            case CYD_TIMER_OP_PAUSE: {
                if (timer->state != CYD_TIMER_RUNNING) {
                    break;
                }
                const uint32_t left = cyd_model_timer_remaining_ms(row, now_ms);
                if (left == 0) {
                    // Already past the deadline: leave it RUNNING so the next tick completes it and
                    // emits timer_done; pausing here would swallow the completion alert/event.
                    break;
                }
                timer->remaining_ms = left;
                timer->deadline_ms = 0;
                timer->state = CYD_TIMER_PAUSED;
                changed = true;
                break;
            }
            case CYD_TIMER_OP_RESET:
            default: {
                if (timer->state != CYD_TIMER_IDLE || timer->remaining_ms != full_ms) {
                    timer->state = CYD_TIMER_IDLE;
                    timer->remaining_ms = full_ms;
                    timer->deadline_ms = 0;
                    changed = true;
                }
                break;
            }
        }
        if (changed) {
            s_screen.rev++;
        }
        moved = changed;
        break;
    }
    unlock();
    if (changed_out != NULL) {
        *changed_out = moved;
    }
    return found;
}

bool cyd_model_timer_tick(uint32_t now_ms, char *done_id, size_t cap) {
    bool completed = false;
    lock();
    for (int i = 0; i < s_screen.row_count; i++) {
        cyd_row_t *row = &s_screen.rows[i];
        if (row->type != CYD_ROW_TIMER || row->timer.state != CYD_TIMER_RUNNING) {
            continue;
        }
        if ((int32_t)(now_ms - row->timer.deadline_ms) < 0) {
            continue;
        }
        row->timer.state = CYD_TIMER_DONE;
        row->timer.remaining_ms = 0;
        row->timer.deadline_ms = 0;
        s_screen.rev++;
        if (done_id != NULL && cap > 0) {
            copy_str(done_id, cap, row->id);
        }
        completed = true;
        break;
    }
    unlock();
    return completed;
}
