// The screen document: title + up to 8 typed rows, fixed arrays, no malloc.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define CYD_MAX_ROWS 8
#define CYD_TITLE_LEN 33
#define CYD_ID_LEN 33
#define CYD_LABEL_LEN 25
#define CYD_VALUE_LEN 25
#define CYD_UNIT_LEN 10
#define CYD_ENTITY_LEN 64
#define CYD_SERVICE_LEN 33
#define CYD_FIELD_LEN 25
#define CYD_ATTR_LEN 25
#define CYD_EVENT_LEN 25
#define CYD_DATA_LEN 41

// New dashboard row types. The item counts are the contract limits (MCP-API.md).
#define CYD_SCENE_ITEMS_MAX 4
#define CYD_MULTI_ITEMS_MAX 3
#define CYD_ENTITY_OPTIONS_MAX 4   // select/input_select option buttons on the entity sheet
#define CYD_OPTION_LEN 25          // option text: <= 24 chars, JSON-safe
#define CYD_SCENE_LABEL_LEN 11   // scene_bar label: <= 10 chars
#define CYD_ITEM_LABEL_LEN 17    // multi_status item label: <= 16 chars
#define CYD_SENDER_LEN 17        // message sender: <= 16 chars
#define CYD_TEXT_LEN 121         // message text: <= 120 chars

typedef enum {
    CYD_ROW_STATUS = 0,
    CYD_ROW_ACTION,
    CYD_ROW_TOGGLE,
    CYD_ROW_STEPPER,
    CYD_ROW_DIVIDER,
    // Appended so existing enum values (and persisted JSON) keep their meaning.
    CYD_ROW_CLIMATE,
    CYD_ROW_MULTI_STATUS,
    CYD_ROW_SCENE_BAR,
    CYD_ROW_MESSAGE,
    // Generic HA entity row: label + live state + a domain-appropriate action sheet.
    CYD_ROW_ENTITY,
    // Countdown timer row: label + M:SS remaining; a tap opens a Start/Pause/Reset sheet.
    CYD_ROW_TIMER,
    // Clock row: local HH:MM (SNTP wall clock + display policy UTC offset), optional date line.
    CYD_ROW_CLOCK,
} cyd_row_type_t;

typedef enum {
    CYD_TONE_DEFAULT = 0,
    CYD_TONE_OK,
    CYD_TONE_WARN,
    CYD_TONE_ERR,
    CYD_TONE_MUTED,
} cyd_tone_t;

// Runtime visual presets. The screen document carries the choice; the firmware owns the pixels.
typedef enum {
    CYD_THEME_SLATE = 0, // default: dark, low-glare
    CYD_THEME_PAPER,     // light preset
    CYD_THEME_CONTRAST,  // black, large type, 44 px targets
} cyd_theme_t;

typedef enum {
    CYD_ACTION_NONE = 0,
    CYD_ACTION_EVENT,
    CYD_ACTION_HA,
    CYD_ACTION_HA_SCENE,
    // Fires a Home Assistant event (POST /api/events/<event>, `data` as its string payload) so an
    // HA automation can react or wake an agent without one holding a call open.
    CYD_ACTION_HA_EVENT,
} cyd_action_kind_t;

typedef struct {
    cyd_action_kind_t kind;
    char domain[20];
    char service[CYD_SERVICE_LEN];
    char entity[CYD_ENTITY_LEN];
    char event[CYD_EVENT_LEN];
    char data[CYD_DATA_LEN];
} cyd_action_t;

// One button in a scene_bar. No runtime state: a tap runs scene.turn_on.
typedef struct {
    char label[CYD_SCENE_LABEL_LEN];
    char entity[CYD_ENTITY_LEN];
} cyd_scene_item_t;

// One cell of a multi_status row. `value` is static unless `entity` is set; when `attr` is also set
// the poller reads that attribute, otherwise it reads the entity state.
typedef struct {
    char label[CYD_ITEM_LABEL_LEN];
    char value[CYD_VALUE_LEN];
    char unit[CYD_UNIT_LEN];
    char entity[CYD_ENTITY_LEN];
    char attr[CYD_ATTR_LEN];
    cyd_tone_t tone;
} cyd_multi_item_t;

typedef struct {
    char sender[CYD_SENDER_LEN];
    char text[CYD_TEXT_LEN];
    // Device-owned Unix epoch seconds when the content was set/updated; 0 = clock unsynchronised.
    uint32_t ts;
} cyd_message_t;

// One choice on an entity row's select/input_select sheet. A select carries its own option list
// (there is no reliable way to read it from the polled state alone), capped at four.
typedef struct {
    char label[CYD_OPTION_LEN];
} cyd_entity_option_t;

// Climate runtime values are thousandths (no float printf, no drift on 0.5 steps), like the
// stepper. The parser seeds the fallback range 5..30 / 0.5; the poller overwrites it from HA.
typedef struct {
    int32_t current_value_m;
    int32_t target_value_m;
    char current_unit[CYD_UNIT_LEN];
} cyd_climate_t;

// Timer row: `seconds` is the document's configured duration (1..86400); the rest is RAM-only
// runtime state (a reboot returns every timer to IDLE with the configured duration).
#define CYD_TIMER_MAX_SECONDS 86400u
typedef enum {
    CYD_TIMER_IDLE = 0, // not started; remaining_ms == seconds * 1000
    CYD_TIMER_RUNNING,  // deadline_ms is the monotonic ms deadline (cyd_events_now_ms())
    CYD_TIMER_PAUSED,   // remaining_ms holds the frozen remainder
    CYD_TIMER_DONE,     // reached zero; remaining_ms == 0
} cyd_timer_state_t;

typedef enum {
    CYD_TIMER_OP_START = 0,
    CYD_TIMER_OP_PAUSE,
    CYD_TIMER_OP_RESET,
} cyd_timer_op_t;

typedef struct {
    uint32_t seconds;
    cyd_timer_state_t state;
    uint32_t remaining_ms;
    uint32_t deadline_ms;
} cyd_timer_t;

// Clock row: the time comes from SNTP + the display policy's UTC offset; only the date line is
// document content (shown by default).
typedef struct {
    bool show_date;
} cyd_clock_t;

typedef struct {
    char id[CYD_ID_LEN];
    char label[CYD_LABEL_LEN];
    cyd_row_type_t type;
    char value[CYD_VALUE_LEN];
    char unit[CYD_UNIT_LEN];
    cyd_tone_t tone;
    char entity[CYD_ENTITY_LEN];
    char attr[CYD_ATTR_LEN];
    bool on;
    // Stepper numbers are stored in thousandths: no float printf, no drift on 0.5 steps.
    int32_t value_m;
    int32_t min_m;
    int32_t max_m;
    int32_t step_m;
    char service[CYD_SERVICE_LEN];
    char field[CYD_FIELD_LEN];
    // A row is exactly one payload kind. The union keeps cyd_screen_t small enough that the boot
    // builders can still hold one on the 6 KB main task (F15).
    union {
        cyd_action_t action;
        cyd_scene_item_t scene_items[CYD_SCENE_ITEMS_MAX];
        cyd_multi_item_t multi_items[CYD_MULTI_ITEMS_MAX];
        cyd_message_t message;
        cyd_climate_t climate;
        cyd_entity_option_t entity_options[CYD_ENTITY_OPTIONS_MAX];
        cyd_timer_t timer;
        cyd_clock_t clock;
    };
    uint8_t item_count;
} cyd_row_t;

typedef struct {
    uint32_t rev;
    char title[CYD_TITLE_LEN];
    cyd_theme_t theme;
    int row_count;
    cyd_row_t rows[CYD_MAX_ROWS];
} cyd_screen_t;

// Optional patch for row_update.
typedef struct {
    bool has_value;
    char value[CYD_VALUE_LEN];
    bool has_on;
    bool on;
    bool has_tone;
    cyd_tone_t tone;
    bool has_label;
    char label[CYD_LABEL_LEN];
} cyd_row_patch_t;

void cyd_model_init(void);

// Copies the current screen under the model lock.
void cyd_model_snapshot(cyd_screen_t *out);
uint32_t cyd_model_rev(void);
// The current row count only (a cyd_screen_t copy is ~5.8 KB, too much for an HTTP worker stack).
int cyd_model_row_count(void);
// The current theme only (cheaper than a full snapshot for a compiled screen).
cyd_theme_t cyd_model_theme(void);
// Incremented only when the row structure changes (screen_set), so the UI can skip a rebuild.
uint32_t cyd_model_struct_gen(void);

// Replaces the screen from a JSON document. Returns ESP_OK, ESP_ERR_INVALID_ARG for a bad document
// (with a human-readable reason in `err`), or ESP_ERR_NO_MEM when the cache cannot be written.
esp_err_t cyd_model_set_json(const char *json, size_t len, char *err, size_t err_cap);

// Replaces the whole screen from C structures (default boot screens).
void cyd_model_set(const cyd_screen_t *screen);

// The JSON reader/writer behind cyd_model_set_json / cyd_model_to_json (model/model_json.c).
esp_err_t cyd_model_parse_json(const char *json, size_t len, cyd_screen_t *out, char *err,
                               size_t err_cap);
bool cyd_model_write_json(const cyd_screen_t *screen, char *out, size_t cap);

// Applies a small screen edit document {title?,theme?,clear?,set?:[row],delete?:[id]} to `screen` in
// place: clear empties the rows, delete removes ids, set inserts a row or replaces the one with the
// same id (max 8, unique). Pure and single-threaded: the caller owns the buffer, so a rejection
// leaves only a discarded scratch copy half-edited.
esp_err_t cyd_model_apply_edit(cyd_screen_t *screen, const char *json, size_t len, char *err,
                               size_t err_cap);

// Applies an edit document to the live screen under the model lock. Bumps rev and the structure
// generation only when the resulting screen differs (so an edit that changes nothing is a no-op),
// and returns ESP_OK either way.
esp_err_t cyd_model_edit_json(const char *json, size_t len, char *err, size_t err_cap);

// Patches one row in place. Returns false when the id is unknown or a limit is violated.
bool cyd_model_patch_row(const char *id, const cyd_row_patch_t *patch, char *err, size_t err_cap);
bool cyd_model_set_row_value(const char *id, const char *value, cyd_tone_t tone);
bool cyd_model_set_row_on(const char *id, bool on);

// Poller updates: change one row in place and bump rev only when something actually differs.
// Returns true when the model changed.
bool cyd_model_set_row_climate(const char *id, int32_t current_m, const char *current_unit,
                               int32_t target_m, const char *unit, int32_t min_m, int32_t max_m,
                               int32_t step_m);
bool cyd_model_set_row_item_value(const char *id, int item_index, const char *value);

// Poller update for an entity row: live state text, numeric value (for number/input_number), tone
// and the on flag in one pass, bumping rev only when something differs. Returns true on a change.
bool cyd_model_set_row_entity(const char *id, const char *value, int32_t value_m, cyd_tone_t tone,
                              bool on);

// Timer row control (the timer sheet). `now_ms` is the monotonic clock (cyd_events_now_ms()).
// START runs from the full duration when idle or done, resumes when paused; PAUSE freezes the
// remainder; RESET returns to idle with the full duration. Bumps rev only on a real change.
// Returns false when no timer row carries `id`; `changed` (optional) reports whether the state
// actually moved, so the caller only emits an event for a real control.
bool cyd_model_timer_control(const char *id, cyd_timer_op_t op, uint32_t now_ms, bool *changed);
// Pure: remaining milliseconds at `now_ms` (0 when done; the full duration when idle).
uint32_t cyd_model_timer_remaining_ms(const cyd_row_t *row, uint32_t now_ms);
// Completes one running timer whose deadline has passed: state DONE, remaining 0, one rev bump.
// Returns true when a timer was completed (writing the row id into `done_id`); call in a loop.
bool cyd_model_timer_tick(uint32_t now_ms, char *done_id, size_t cap);

// Pure semantic equality of two screens, ignoring `rev` (screen_set no-op detection).
bool cyd_model_screen_equal(const cyd_screen_t *a, const cyd_screen_t *b);

// Writes the current screen as JSON into `out`. Returns false when the buffer is too small.
bool cyd_model_to_json(char *out, size_t cap);

// Looks up a row by id under the lock; false when absent. The copy is safe to use after return.
bool cyd_model_find_row(const char *id, cyd_row_t *out);

const char *cyd_tone_name(cyd_tone_t tone);
cyd_tone_t cyd_tone_parse(const char *text);

// Theme names are part of the screen-document contract ("slate" | "paper" | "contrast").
const char *cyd_theme_name(cyd_theme_t theme);
cyd_theme_t cyd_theme_parse(const char *text);
