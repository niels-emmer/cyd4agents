#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

// Home Assistant REST client. Credentials come from NVS (serial: CYDHA <base-url> <token>).
void cyd_ha_start(void);
bool cyd_ha_configured(void);
bool cyd_ha_connected(void);

// Calls a service. `entity` may be NULL; `data_json` may be NULL or an object body.
esp_err_t cyd_ha_call(const char *domain, const char *service, const char *entity_id,
                      const char *data_json);

// Reads one entity's state into `state` (fixed 48-byte field). `json_out`, when non-NULL, receives
// the full entity object (bounded).
esp_err_t cyd_ha_get_state(const char *entity_id, char *state, size_t state_cap);

// Writes {"entity":..,"state":..} entries for scenes, up to `max`.
int cyd_ha_scenes_json(char *out, size_t cap);

// Writes [{"entity":..,"state":..}] for the requested entity or domain.
int cyd_ha_states_json(const char *entity, const char *domain, char *out, size_t cap);

// 5 s staggered poll of every entity-bound row; updates the model and reports changes.
void cyd_ha_poll_start(void);
