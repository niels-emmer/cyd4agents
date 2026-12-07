// Generic Home Assistant entity rows: domain inference, the sheet's action list and the live-state
// mapping. Pure and LVGL-free so the host tests can prove the DOMAIN -> service table and the tone
// rules without a panel; ui.c renders the actions and app.c dispatches them through
// cyd_ha_call_async(). The device owns every rectangle (I2); an agent only names an entity.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "model.h"

// The domains an `entity` row can drive. climate keeps its own row type (thermostat sheet).
// A whitelist, not a pattern: the discovery template and the service table both key off it.
bool cyd_entity_domain_allowed(const char *domain);

// Writes the "domain" prefix of "domain.object_id" into `out`. False when the entity has no valid
// prefix or the prefix is longer than `cap-1`.
bool cyd_entity_domain_of(const char *entity, char *out, size_t cap);

// The sheet action the row offers. STEP_DOWN/STEP_UP carry a milli value; SELECT carries the option
// index; every other op maps to one fixed HA service.
typedef enum {
    CYD_ENTITY_OP_ON = 0,
    CYD_ENTITY_OP_OFF,
    CYD_ENTITY_OP_OPEN,
    CYD_ENTITY_OP_STOP,
    CYD_ENTITY_OP_CLOSE,
    CYD_ENTITY_OP_LOCK,
    CYD_ENTITY_OP_UNLOCK,
    CYD_ENTITY_OP_PLAY_PAUSE,
    CYD_ENTITY_OP_NEXT,
    CYD_ENTITY_OP_PREVIOUS,
    CYD_ENTITY_OP_START,
    CYD_ENTITY_OP_PAUSE,
    CYD_ENTITY_OP_DOCK,
    CYD_ENTITY_OP_ACTIVATE,
    CYD_ENTITY_OP_SELECT,
    CYD_ENTITY_OP_STEP_DOWN,
    CYD_ENTITY_OP_STEP_UP,
} cyd_entity_op_t;

typedef struct {
    cyd_entity_op_t op;
    const char *label;   // button text (a static literal, or the row's option text for SELECT)
    const char *domain;  // HA service domain, e.g. "cover"
    const char *service; // HA service name, e.g. "open_cover"
    int option;          // SELECT: the row->entity_options index; otherwise -1
} cyd_entity_action_t;

// Fills up to `cap` actions for the row's domain and returns the count; 0 for a row that cannot act.
// For number/input_number the two actions are STEP_DOWN then STEP_UP (the sheet draws a stepper).
int cyd_entity_actions(const cyd_row_t *row, cyd_entity_action_t *out, int cap);

// True when the row drives a numeric entity (number/input_number).
bool cyd_entity_is_number(const cyd_row_t *row);

// The text a row shows for a live state. A scene's HA state is the last-activated timestamp, not a
// status, so a scene reads "Ready" (or stays "unavailable"/"unknown") instead of a raw timestamp.
void cyd_entity_state_text(const char *entity, const char *state, char *out, size_t cap);

// Live-state tone: on/open/unlocked/playing/cleaning are OK, off/closed/locked/idle/docked are
// muted, unavailable/unknown are ERR, anything else is DEFAULT.
cyd_tone_t cyd_entity_state_tone(const char *state);

// One stepper press, clamped to the row's min/max/step grid (absolute direction: +1 or -1).
int32_t cyd_entity_step_milli(const cyd_row_t *row, int direction, int32_t value_m);

// Parses a numeric HA state ("21.5") into thousandths. False when the text is not a number.
bool cyd_entity_parse_number(const char *state, int32_t *milli);

// Builds the JSON service-data object for one action: {"value":n} for STEP_UP/STEP_DOWN,
// {"option":"..."} for SELECT, and "{}" for a service that needs no data. Writes into `out`.
bool cyd_entity_action_body(const cyd_row_t *row, const cyd_entity_action_t *action, int32_t number_m,
                            char *out, size_t cap);
