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

typedef enum {
    CYD_ROW_STATUS = 0,
    CYD_ROW_ACTION,
    CYD_ROW_TOGGLE,
    CYD_ROW_STEPPER,
    CYD_ROW_DIVIDER,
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
} cyd_action_kind_t;

typedef struct {
    cyd_action_kind_t kind;
    char domain[20];
    char service[CYD_SERVICE_LEN];
    char entity[CYD_ENTITY_LEN];
    char event[CYD_EVENT_LEN];
    char data[CYD_DATA_LEN];
} cyd_action_t;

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
    cyd_action_t action;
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

// Patches one row in place. Returns false when the id is unknown or a limit is violated.
bool cyd_model_patch_row(const char *id, const cyd_row_patch_t *patch, char *err, size_t err_cap);
bool cyd_model_set_row_value(const char *id, const char *value, cyd_tone_t tone);
bool cyd_model_set_row_on(const char *id, bool on);

// Writes the current screen as JSON into `out`. Returns false when the buffer is too small.
bool cyd_model_to_json(char *out, size_t cap);

// Looks up a row by id under the lock; false when absent. The copy is safe to use after return.
bool cyd_model_find_row(const char *id, cyd_row_t *out);

const char *cyd_tone_name(cyd_tone_t tone);
cyd_tone_t cyd_tone_parse(const char *text);

// Theme names are part of the screen-document contract ("slate" | "paper" | "contrast").
const char *cyd_theme_name(cyd_theme_t theme);
cyd_theme_t cyd_theme_parse(const char *text);
