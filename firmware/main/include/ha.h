#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"

// Home Assistant REST client. Credentials come from NVS (serial: CYDHA <base-url> <token>).
void cyd_ha_start(void);
bool cyd_ha_configured(void);
// True after the most recent HA HTTP call succeeded (states, call, scenes or poll), false after the
// most recent one failed. It tracks reachability, not whether any row happens to be bound.
bool cyd_ha_connected(void);

// Character-set validation for request components interpolated into an HA URL or body (F1).
// `domain`/`service` use [a-z0-9_]+, `entity_id` uses [a-z0-9_.]+ (HA's own charset).
bool cyd_ha_valid_name(const char *text);
bool cyd_ha_valid_entity(const char *text);

// Runtime-configurable HA endpoint. The token is accepted and stored but never returned or logged.
typedef struct {
    char url[97];
    bool configured;
    bool has_token;
} cyd_ha_config_t;

typedef struct {
    bool ok;
    char url[97];
    bool has_token;
    char error[128];  // client-safe reason, empty on success
} cyd_ha_config_result_t;

// Pure validation: NULL when the value is acceptable, otherwise a client-safe reason. A URL must be
// plain http:// (this MCU has no TLS client); an https:// URL gets a "use the LAN plain-HTTP
// endpoint" message.
const char *cyd_ha_url_problem(const char *url);
const char *cyd_ha_token_problem(const char *token);

// Returns the effective configuration; never includes the token, only whether one is set.
cyd_ha_config_t cyd_ha_config_get(void);

// Applies a new url and/or token (NULL keeps the current value), persists to the same NVS keys the
// serial `CYDHA` line uses (namespace `cyd`: `ha_url`, `ha_token`), re-initialises the client and
// starts polling if it was not running. Never logs the token.
cyd_ha_config_result_t cyd_ha_config_set(const char *url, const char *token);

// The fixed, bounded attribute subset ha_states returns. HA's full attributes object does not fit
// the device's response buffers, so only these keys are kept (documented in MCP-API). The climate
// range keys are also what the poller uses to fill a climate row.
typedef struct {
    bool has_friendly_name;
    char friendly_name[48];
    bool has_unit;
    char unit[16];
    bool has_current_temperature;
    double current_temperature;
    bool has_brightness;
    long brightness;
    bool has_temperature;
    double temperature;
    bool has_min_temp;
    double min_temp;
    bool has_max_temp;
    double max_temp;
    bool has_target_temp_step;
    double target_temp_step;
} cyd_ha_attrs_t;

// Calls a service. `entity` may be NULL; `data_json` may be NULL or an object body.
// Returns ESP_ERR_INVALID_ARG if domain/service/entity fails charset validation.
esp_err_t cyd_ha_call(const char *domain, const char *service, const char *entity_id,
                      const char *data_json);

// UI-originated service call: copies the call into a bounded queue drained by the HA worker and
// returns immediately, so an LVGL tap handler never holds its lock across a network request. The
// job owns its strings, so changing the screen while it is queued cannot invalidate it. `fail_toast`,
// when non-NULL, is shown asynchronously if the call fails. Returns ESP_OK when queued;
// ESP_ERR_INVALID_STATE when HA is unconfigured; ESP_ERR_INVALID_ARG on a bad component; or
// ESP_ERR_NO_MEM/ESP_ERR_TIMEOUT when the worker cannot be created or the queue is full (a dropped
// tap). Ordering between queued taps is FIFO.
esp_err_t cyd_ha_call_async(const char *domain, const char *service, const char *entity_id,
                            const char *data_json, const char *fail_toast);

// Fires a Home Assistant event (POST /api/events/<event_type>) with `data` as its string payload
// ({"data":"<text>"}, or {} when empty). Queued on the HA worker for UI taps, so an action row can
// wake an HA automation (and through it an agent) without anyone holding a call open. `event` must
// match [a-z0-9_]+ and `data` is capped at 40 chars (CYD_DATA_LEN - 1). Returns the same codes as
// cyd_ha_call_async (ESP_ERR_INVALID_STATE when HA is unconfigured, ESP_ERR_INVALID_ARG on a bad
// name/value, ESP_ERR_TIMEOUT when the queue is full).
esp_err_t cyd_ha_event_async(const char *event, const char *data, const char *fail_toast);

// Reads one entity's state into `state` (fixed 48-byte field). `attributes`, when non-NULL, receives
// the fixed attribute subset above.
esp_err_t cyd_ha_get_state(const char *entity_id, char *state, size_t state_cap);
esp_err_t cyd_ha_get_state_full(const char *entity_id, char *state, size_t state_cap,
                                cyd_ha_attrs_t *attributes);

// Pure: parses one /api/states/<entity> response object into state + the attribute subset.
bool cyd_ha_parse_state(const char *json, size_t len, char *state, size_t state_cap,
                        cyd_ha_attrs_t *attributes);

// Pure: reads one named attribute (string, number, bool or null) out of the same response object.
// Returns false when the attribute is absent, null or the body is malformed.
bool cyd_ha_parse_attribute(const char *json, size_t len, const char *attr, char *out, size_t cap);

// Reads one named attribute directly from HA. Used by multi_status items that bind entity + attr.
esp_err_t cyd_ha_get_attr(const char *entity_id, const char *attr, char *value, size_t cap);

// Pure: writes one {"entity","state","attrs"} object (no array wrapper). Returns bytes written, or
// -1 when it does not fit `cap`. `entity` must already be validated by the caller.
int cyd_ha_format_state_entry(const char *entity, const char *state,
                              const cyd_ha_attrs_t *attributes, char *out, size_t cap);

// Lists every scene HA knows about, not only the scenes bound to the current screen. Uses one
// fixed, server-side template through POST /api/template (no caller input reaches it), so there is
// no injection surface. Writes [{"entity":..,"name":..}] and returns the number of scenes (capped at
// 48). Returns -1 on a transport failure, a non-2xx status or a too-small `out`; an empty 200 body
// is a valid empty list (0). Never crashes on malformed output.
int cyd_ha_scenes_json(char *out, size_t cap);

// Pure: parses the POST /api/template result, one "entity_id|friendly_name" per line. Lines that are
// empty, lack a '|', carry an invalid entity id or were cut off by a capped capture are skipped.
// Writes the same JSON array as cyd_ha_scenes_json; returns the count (<= 48) or -1 if `out` cannot
// hold even "[]". Host-tested directly in tests/test_ha.c.
int cyd_ha_parse_scene_lines(const char *text, size_t len, char *out, size_t cap);

// Lists every entity in one whitelisted domain (light, switch, fan, cover, lock, media_player,
// vacuum, scene, select, input_select, number, input_number) through one fixed, caller-input-free
// POST /api/template (4 KB capture, at most 48 entries). Writes
// [{"entity":..,"name":..,"state":..}] and returns the count. -1 on a transport failure, a non-2xx
// status or a missing/unsupported domain; an empty 200 body is a valid empty list (0).
int cyd_ha_entities_json(const char *domain, int limit, char *out, size_t cap);

// Pure: parses the "entity_id|state|friendly_name" lines the entity template emits. A two-field line
// ("entity|name") is still accepted. Lines that are empty, lack a separator, carry an invalid entity
// id or were cut off by a capped capture are skipped. Writes the same array as cyd_ha_entities_json;
// returns the count (<= limit, <= 48) or -1 if `out` cannot hold even "[]". Host-tested.
int cyd_ha_parse_entity_lines(const char *text, size_t len, int limit, char *out, size_t cap);

// True when `domain` is one the entity tool and the entity row accept (one whitelist, entity.h).
bool cyd_ha_entity_domain_allowed(const char *domain);

// Writes [{"entity":..,"state":..,"attrs":{..}}] for an arbitrary entity (direct read) or for the
// bound rows matching `domain`; both NULL means every bound entity. Returns the number of entries,
// or -1 when a directly requested entity could not be read, or -2 when the bound-entity screen
// snapshot could not be allocated (both so the caller can return 503).
int cyd_ha_states_json(const char *entity, const char *domain, char *out, size_t cap);

#if defined(CYD_HA_HOST_TEST)
// Host-test hook: install a valid HA configuration without NVS. Not built into the firmware.
void cyd_ha_test_set(const char *url, const char *token);
// Host-test hook: run one poll cycle synchronously (the real poller is a task).
void cyd_ha_test_poll_once(void);
// Host-test hooks for the async tap queue: an enqueue performs no I/O; the test drains one job
// explicitly through the same request path the device worker uses.
int cyd_ha_test_async_pending(void);
esp_err_t cyd_ha_test_async_run_one(void);
void cyd_ha_test_async_reset(void);
#endif

// 5 s staggered poll of every entity-bound row; updates the model and reports changes. Polls
// status/toggle/climate rows and multi_status items with an entity, at most 8 entities in total.
void cyd_ha_poll_start(void);
