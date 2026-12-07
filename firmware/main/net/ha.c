#include "ha.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "json.h"
#include "model.h"
#include "nvs.h"
#include "ui.h"

static const char *TAG = "ha";

#define HA_NS "cyd"
#define HA_KEY_URL "ha_url"
#define HA_KEY_TOKEN "ha_token"
#define HA_TIMEOUT_MS 4000
#define HA_BODY_MAX 2048
// Scene listing: HA renders one line per scene through a fixed template. 48 matches the panel's
// ceiling for a list a human could scan, and the body cap comfortably holds 48 realistic lines
// (entity id + friendly name + separator); a longer name or a capped capture drops the line, never
// the buffer.
#define HA_SCENE_MAX 48
#define HA_SCENE_BODY_MAX 4096

static char s_base_url[97];
// 512 characters: a real HA long-lived JWT is ~200, but the browser setup form and `ha_config_set`
// both advertise a 512-byte ceiling, so the store must actually hold one.
static char s_token[513];
static bool s_configured;
static volatile bool s_up;
static SemaphoreHandle_t s_lock;
// Shared /api/states response buffer: every HA request is serialised by s_lock, so one buffer is
// safe and keeps 2 KB off both the HTTP worker and the poller's stack.
static char s_state_body[HA_BODY_MAX];

static bool load_config(void) {
    s_base_url[0] = '\0';
    s_token[0] = '\0';
    nvs_handle_t handle;
    if (nvs_open(HA_NS, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }
    size_t url_len = sizeof(s_base_url);
    size_t token_len = sizeof(s_token);
    const bool have_url = nvs_get_str(handle, HA_KEY_URL, s_base_url, &url_len) == ESP_OK &&
                          s_base_url[0] != '\0';
    const bool have_token = nvs_get_str(handle, HA_KEY_TOKEN, s_token, &token_len) == ESP_OK &&
                            s_token[0] != '\0';
    nvs_close(handle);
    return have_url && have_token;
}

// Writes only the keys the caller supplied, to the same namespace/key pair provision.c uses.
static bool save_config(const char *url, const char *token) {
    nvs_handle_t handle;
    if (nvs_open(HA_NS, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    bool ok = true;
    if (url != NULL && nvs_set_str(handle, HA_KEY_URL, url) != ESP_OK) {
        ok = false;
    }
    if (ok && token != NULL && nvs_set_str(handle, HA_KEY_TOKEN, token) != ESP_OK) {
        ok = false;
    }
    if (ok && nvs_commit(handle) != ESP_OK) {
        ok = false;
    }
    nvs_close(handle);
    return ok;
}

void cyd_ha_start(void) {
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }
    s_configured = load_config();
    if (!s_configured) {
        ESP_LOGW(TAG, "not configured (serial: CYDHA <base-url> <long-lived-token>)");
        return;
    }
    ESP_LOGI(TAG, "configured base=%s", s_base_url);
}

bool cyd_ha_configured(void) {
    return s_configured;
}

bool cyd_ha_connected(void) {
    return s_up;
}

bool cyd_ha_valid_name(const char *text) {
    if (text == NULL || text[0] == '\0') return false;
    for (const char *p = text; *p != '\0'; p++) {
        const char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_') continue;
        return false;
    }
    return true;
}

bool cyd_ha_valid_entity(const char *text) {
    if (text == NULL || text[0] == '\0') return false;
    for (const char *p = text; *p != '\0'; p++) {
        const char c = *p;
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '.') continue;
        return false;
    }
    return true;
}

const char *cyd_ha_url_problem(const char *url) {
    if (url == NULL || url[0] == '\0') return "url is required";
    if (strlen(url) >= sizeof(s_base_url)) return "url is too long";
    if (strncmp(url, "https://", 8) == 0) {
        return "https is not supported; use the LAN plain-HTTP endpoint";
    }
    if (strncmp(url, "http://", 7) != 0) return "url must start with http://";
    if (url[7] == '\0') return "url must include a host";
    for (const char *p = url; *p != '\0'; p++) {
        if ((unsigned char)*p <= 0x20) {
            return "url must not contain spaces or control characters";
        }
        // Reject JSON-breaking characters too: the URL is echoed back in a JSON result, and a
        // quote or backslash here would corrupt that body (or, worse, an embedding document).
        if (*p == '"' || *p == '\\') {
            return "url must not contain quotes or backslashes";
        }
    }
    return NULL;
}

const char *cyd_ha_token_problem(const char *token) {
    if (token == NULL || token[0] == '\0') return "token is required";
    if (strlen(token) >= sizeof(s_token)) return "token is too long";
    return NULL;
}

// Collects the response body. esp_http_client_perform() reads and discards the body itself (it is
// documented to be handled by an application event handler), so esp_http_client_read_response()
// after perform always returns 0. We therefore capture HTTP_EVENT_ON_DATA here, bounded by `cap`.
typedef struct {
    char *out;
    size_t cap;
    size_t used;
    bool overflow;
} ha_capture_t;

static esp_err_t ha_http_event(esp_http_client_event_t *evt) {
    ha_capture_t *capture = (ha_capture_t *)evt->user_data;
    if (evt->event_id == HTTP_EVENT_ON_DATA && capture != NULL && capture->out != NULL &&
        evt->data != NULL && evt->data_len > 0) {
        const size_t len = (size_t)evt->data_len;
        if (capture->used + len < capture->cap) {
            memcpy(capture->out + capture->used, evt->data, len);
            capture->used += len;
            capture->out[capture->used] = '\0';
        } else {
            capture->overflow = true;
        }
    }
    return ESP_OK;
}

// Performs one HTTP request on the calling task. This is deliberately a distinct function so the
// host tests can drive it synchronously; on the device it only ever runs on the dedicated HA worker
// task below. The esp_http_client stack (connect + parse + lwip) does NOT fit the 6144-byte
// esp_http_server worker next to the API/JSON frames, so it must not run there.
static esp_err_t do_http(const char *method, const char *path, const char *body, char *out,
                         size_t out_cap, int *status_out) {
    if (out != NULL && out_cap > 0) out[0] = '\0';
    // base (<=96) + path (<=128) + NUL fits in 256; auth: "Bearer " (7) + token (<=512) in 528.
    char url[256];
    snprintf(url, sizeof(url), "%s%s", s_base_url, path);
    char auth[528];
    snprintf(auth, sizeof(auth), "Bearer %s", s_token);

    ha_capture_t capture = {.out = out, .cap = out_cap, .used = 0, .overflow = false};
    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = HA_TIMEOUT_MS,
        .method = strcmp(method, "POST") == 0 ? HTTP_METHOD_POST : HTTP_METHOD_GET,
        .event_handler = out != NULL ? ha_http_event : NULL,
        .user_data = &capture,
    };
    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        return ESP_ERR_NO_MEM;
    }
    esp_http_client_set_header(client, "Authorization", auth);
    if (body != NULL) {
        esp_http_client_set_header(client, "Content-Type", "application/json");
        esp_http_client_set_post_field(client, body, (int)strlen(body));
    }

    const esp_err_t result = esp_http_client_perform(client);
    const int status = esp_http_client_get_status_code(client);
    const bool ok = result == ESP_OK && status >= 200 && status < 300;
    // Only a 2xx body is a usable result; discard whatever an error response captured.
    if (out != NULL && out_cap > 0 && !ok) {
        out[0] = '\0';
    }
    if (ok && capture.overflow) {
        ESP_LOGW(TAG, "%s %s response exceeded %u bytes; truncated", method, path,
                 (unsigned)out_cap);
    }
    esp_http_client_cleanup(client);
    s_up = ok;
    if (status_out != NULL) *status_out = status;
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "%s %s failed: %s", method, path, esp_err_to_name(result));
    } else if (status < 200 || status >= 300) {
        ESP_LOGW(TAG, "%s %s -> HTTP %d", method, path, status);
    }
    return result;
}

#if defined(CYD_HA_HOST_TEST)
// Host build: no scheduler and no worker task, so run the request inline. The programmable
// esp_http_client stub in tests/stubs records the URL/headers and returns canned responses.
static esp_err_t request(const char *method, const char *path, const char *body, char *out,
                         size_t out_cap, int *status_out) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    return do_http(method, path, body, out, out_cap, status_out);
}

// Test-only: install a valid configuration without touching NVS (which the host stub rejects).
void cyd_ha_test_set(const char *url, const char *token) {
    snprintf(s_base_url, sizeof(s_base_url), "%s", url != NULL ? url : "");
    snprintf(s_token, sizeof(s_token), "%s", token != NULL ? token : "");
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }
    s_configured = s_base_url[0] != '\0' && s_token[0] != '\0';
    s_up = false;
}
#else
// --- dedicated HA worker task --------------------------------------------------------------------
//
// Every HA HTTP request runs here, on an 8 KB stack, so callers (the 6144-byte esp_http_server
// worker, the poller, or any future task) never have to carry the esp_http_client stack. Callers
// already serialise requests with s_lock, so a single static job slot is enough: the caller fills
// it, wakes the worker, and blocks until the worker posts the result. The job's string pointers
// point at caller frames that stay valid for the duration of that blocking handoff.
//
// The network call is bounded by HA_TIMEOUT_MS (connect + read); connection refused and an
// unreachable host return promptly, and DNS of a literal IP does not block. A hostname that does
// not resolve is still bounded by the lwip resolver.
#define HA_WORKER_STACK 8192
#define HA_WORKER_PRIO (tskIDLE_PRIORITY + 4)

typedef struct {
    const char *method;
    char path[128];
    const char *body;
    char *out;
    size_t out_cap;
    int status;
    esp_err_t result;
} ha_job_t;

static ha_job_t s_job;
static SemaphoreHandle_t s_start;  // caller -> worker
static SemaphoreHandle_t s_done;   // worker -> caller
static bool s_worker;

static void ha_worker_task(void *arg) {
    (void)arg;
    for (;;) {
        if (xSemaphoreTake(s_start, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        s_job.result =
            do_http(s_job.method, s_job.path, s_job.body, s_job.out, s_job.out_cap, &s_job.status);
        xSemaphoreGive(s_done);
    }
}

static bool ensure_worker(void) {
    if (s_worker) {
        return true;
    }
    if (s_start == NULL) s_start = xSemaphoreCreateBinary();
    if (s_done == NULL) s_done = xSemaphoreCreateBinary();
    if (s_start == NULL || s_done == NULL) {
        return false;
    }
    s_worker = xTaskCreate(ha_worker_task, "ha_http", HA_WORKER_STACK, NULL, HA_WORKER_PRIO, NULL) ==
               pdPASS;
    return s_worker;
}

static esp_err_t request(const char *method, const char *path, const char *body, char *out,
                         size_t out_cap, int *status_out) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!ensure_worker()) {
        return ESP_ERR_NO_MEM;
    }
    s_job.method = method;
    snprintf(s_job.path, sizeof(s_job.path), "%s", path);
    s_job.body = body;
    s_job.out = out;
    s_job.out_cap = out_cap;
    s_job.status = 0;
    s_job.result = ESP_FAIL;
    xSemaphoreGive(s_start);
    // Blocking here is safe: the worker's esp_http_client call is bounded by HA_TIMEOUT_MS, and
    // s_lock already serialises callers, so no second job can overwrite s_job mid-flight.
    if (xSemaphoreTake(s_done, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (status_out != NULL) *status_out = s_job.status;
    return s_job.result;
}
#endif

esp_err_t cyd_ha_call(const char *domain, const char *service, const char *entity_id,
                      const char *data_json) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!cyd_ha_valid_name(domain) || !cyd_ha_valid_name(service)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (entity_id != NULL && entity_id[0] != '\0' && !cyd_ha_valid_entity(entity_id)) {
        return ESP_ERR_INVALID_ARG;
    }
    char path[96];
    snprintf(path, sizeof(path), "/api/services/%s/%s", domain, service);
    char body[512];
    if (data_json != NULL && data_json[0] == '{') {
        const size_t entity_len = entity_id != NULL ? strlen(entity_id) : 0;
        const size_t head = (size_t)snprintf(body, sizeof(body), "{\"entity_id\":\"%s\",",
                                             entity_id != NULL ? entity_id : "");
        const size_t data_len = strlen(data_json);
        if (head + data_len + 1 < sizeof(body)) {
            // Skip the data object's leading '{' and close ours with its trailing '}'.
            memcpy(body + head, data_json + 1, data_len - 2);
            body[head + data_len - 2] = '}';
            body[head + data_len - 1] = '\0';
        } else if (entity_len > 0) {
            snprintf(body, sizeof(body), "{\"entity_id\":\"%s\"}", entity_id);
        }
    } else if (entity_id != NULL) {
        snprintf(body, sizeof(body), "{\"entity_id\":\"%s\"}", entity_id);
    } else {
        snprintf(body, sizeof(body), "{}");
    }
    if (s_lock != NULL) xSemaphoreTake(s_lock, portMAX_DELAY);
    const esp_err_t result = request("POST", path, body, NULL, 0, NULL);
    if (s_lock != NULL) xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "call %s.%s %s -> %s", domain, service, entity_id != NULL ? entity_id : "",
             result == ESP_OK ? "ok" : esp_err_to_name(result));
    return result;
}

// HA types its attributes loosely: a numeric attribute is frequently JSON null when it does not
// apply (for example `brightness` on a light that is off), and a unit may be null too. A null must
// be treated as "absent" and skipped, not as a parse failure that would fail the whole read.
static bool json_is_null(cyd_json_t *cursor) {
    return cyd_json_peek(cursor) == 'n';
}

static bool parse_optional_string(cyd_json_t *cursor, char *out, size_t cap, bool *present) {
    if (json_is_null(cursor)) {
        *present = false;
        return cyd_json_skip(cursor);
    }
    if (!cyd_json_string(cursor, out, cap)) return false;
    *present = true;
    return true;
}

static bool parse_optional_number(cyd_json_t *cursor, double *out, bool *present) {
    if (json_is_null(cursor)) {
        *present = false;
        return cyd_json_skip(cursor);
    }
    if (!cyd_json_number(cursor, out)) return false;
    *present = true;
    return true;
}

static bool parse_attributes(cyd_json_t *cursor, cyd_ha_attrs_t *attrs) {
    memset(attrs, 0, sizeof(*attrs));
    if (!cyd_json_eat(cursor, '{')) return false;
    if (cyd_json_eat(cursor, '}')) return true;
    do {
        char name[32];
        if (!cyd_json_member(cursor, name, sizeof(name))) return false;
        if (strcmp(name, "friendly_name") == 0) {
            if (!parse_optional_string(cursor, attrs->friendly_name, sizeof(attrs->friendly_name),
                                       &attrs->has_friendly_name)) {
                return false;
            }
        } else if (strcmp(name, "unit_of_measurement") == 0) {
            if (!parse_optional_string(cursor, attrs->unit, sizeof(attrs->unit), &attrs->has_unit)) {
                return false;
            }
        } else if (strcmp(name, "current_temperature") == 0) {
            if (!parse_optional_number(cursor, &attrs->current_temperature,
                                       &attrs->has_current_temperature)) {
                return false;
            }
        } else if (strcmp(name, "temperature") == 0) {
            if (!parse_optional_number(cursor, &attrs->temperature, &attrs->has_temperature)) {
                return false;
            }
        } else if (strcmp(name, "min_temp") == 0) {
            if (!parse_optional_number(cursor, &attrs->min_temp, &attrs->has_min_temp)) {
                return false;
            }
        } else if (strcmp(name, "max_temp") == 0) {
            if (!parse_optional_number(cursor, &attrs->max_temp, &attrs->has_max_temp)) {
                return false;
            }
        } else if (strcmp(name, "target_temp_step") == 0) {
            if (!parse_optional_number(cursor, &attrs->target_temp_step,
                                       &attrs->has_target_temp_step)) {
                return false;
            }
        } else if (strcmp(name, "brightness") == 0) {
            double value = 0;
            bool present = false;
            if (!parse_optional_number(cursor, &value, &present)) return false;
            if (present) {
                attrs->brightness = (long)value;
                attrs->has_brightness = true;
            }
        } else if (!cyd_json_skip(cursor)) {
            return false;
        }
    } while (cyd_json_eat(cursor, ','));
    return true;
}

bool cyd_ha_parse_state(const char *json, size_t len, char *state, size_t state_cap,
                        cyd_ha_attrs_t *attributes) {
    if (attributes != NULL) memset(attributes, 0, sizeof(*attributes));
    cyd_json_t cursor;
    cyd_json_init(&cursor, json, len);
    if (!cyd_json_eat(&cursor, '{')) return false;
    if (cyd_json_eat(&cursor, '}')) return false;
    bool have_state = false;
    do {
        char name[32];
        if (!cyd_json_member(&cursor, name, sizeof(name))) return false;
        if (strcmp(name, "state") == 0) {
            if (!cyd_json_string(&cursor, state, state_cap)) return false;
            have_state = true;
        } else if (strcmp(name, "attributes") == 0) {
            if (attributes != NULL) {
                if (!parse_attributes(&cursor, attributes)) return false;
            } else if (!cyd_json_skip(&cursor)) {
                return false;
            }
        } else if (!cyd_json_skip(&cursor)) {
            return false;
        }
    } while (cyd_json_eat(&cursor, ','));
    return have_state;
}

bool cyd_ha_parse_attribute(const char *json, size_t len, const char *attr, char *out, size_t cap) {
    if (out != NULL && cap > 0) out[0] = '\0';
    if (json == NULL || attr == NULL || attr[0] == '\0' || out == NULL || cap == 0) return false;
    cyd_json_t cursor;
    cyd_json_init(&cursor, json, len);
    if (!cyd_json_eat(&cursor, '{')) return false;
    if (cyd_json_eat(&cursor, '}')) return false;
    do {
        char name[32];
        if (!cyd_json_member(&cursor, name, sizeof(name))) return false;
        if (strcmp(name, "attributes") == 0) {
            if (!cyd_json_eat(&cursor, '{')) {
                // A null attributes object is simply "not found".
                if (!cyd_json_skip(&cursor)) return false;
                continue;
            }
            if (cyd_json_eat(&cursor, '}')) return false;
            do {
                char member[32];
                if (!cyd_json_member(&cursor, member, sizeof(member))) return false;
                if (strcmp(member, attr) == 0) {
                    if (cyd_json_peek(&cursor) == 'n') return false;
                    if (cyd_json_peek(&cursor) == '"') {
                        return cyd_json_string(&cursor, out, cap);
                    }
                    const char *raw = NULL;
                    size_t span = 0;
                    if (!cyd_json_raw(&cursor, &raw, &span) || span == 0 || span >= cap) {
                        return false;
                    }
                    memcpy(out, raw, span);
                    out[span] = '\0';
                    return true;
                }
                if (!cyd_json_skip(&cursor)) return false;
            } while (cyd_json_eat(&cursor, ','));
            return false;
        }
        if (!cyd_json_skip(&cursor)) return false;
    } while (cyd_json_eat(&cursor, ','));
    return false;
}

esp_err_t cyd_ha_get_state_full(const char *entity_id, char *state, size_t state_cap,
                                cyd_ha_attrs_t *attributes) {
    if (!s_configured) return ESP_ERR_INVALID_STATE;
    if (state == NULL || state_cap == 0) return ESP_ERR_INVALID_ARG;
    if (!cyd_ha_valid_entity(entity_id)) return ESP_ERR_INVALID_ARG;
    char path[128];
    snprintf(path, sizeof(path), "/api/states/%s", entity_id);
    if (s_lock != NULL) xSemaphoreTake(s_lock, portMAX_DELAY);
    const esp_err_t result = request("GET", path, NULL, s_state_body, sizeof(s_state_body), NULL);
    if (s_lock != NULL) xSemaphoreGive(s_lock);
    if (result != ESP_OK) return result;
    return cyd_ha_parse_state(s_state_body, strlen(s_state_body), state, state_cap, attributes)
               ? ESP_OK
               : ESP_ERR_INVALID_RESPONSE;
}

esp_err_t cyd_ha_get_attr(const char *entity_id, const char *attr, char *value, size_t cap) {
    if (!s_configured) return ESP_ERR_INVALID_STATE;
    if (value == NULL || cap == 0 || attr == NULL || attr[0] == '\0') return ESP_ERR_INVALID_ARG;
    if (!cyd_ha_valid_entity(entity_id)) return ESP_ERR_INVALID_ARG;
    char path[128];
    snprintf(path, sizeof(path), "/api/states/%s", entity_id);
    if (s_lock != NULL) xSemaphoreTake(s_lock, portMAX_DELAY);
    const esp_err_t result = request("GET", path, NULL, s_state_body, sizeof(s_state_body), NULL);
    if (s_lock != NULL) xSemaphoreGive(s_lock);
    if (result != ESP_OK) return result;
    return cyd_ha_parse_attribute(s_state_body, strlen(s_state_body), attr, value, cap)
               ? ESP_OK
               : ESP_ERR_INVALID_RESPONSE;
}

esp_err_t cyd_ha_get_state(const char *entity_id, char *state, size_t state_cap) {
    return cyd_ha_get_state_full(entity_id, state, state_cap, NULL);
}

static bool row_entity_matches(const char *entity, const char *domain) {
    if (entity == NULL || entity[0] == '\0') return false;
    if (domain == NULL || domain[0] == '\0') return true;
    const size_t len = strlen(domain);
    return strncmp(entity, domain, len) == 0 && entity[len] == '.';
}

// JSON string escaping for HA-supplied values (a state or friendly name may contain quotes).
static void json_escape(char *dst, size_t cap, const char *src) {
    size_t used = 0;
    if (cap == 0) return;
    for (const unsigned char *p = (const unsigned char *)src; *p != '\0'; p++) {
        const char *replacement = NULL;
        char unicode[7];
        switch (*p) {
            case '"': replacement = "\\\""; break;
            case '\\': replacement = "\\\\"; break;
            case '\n': replacement = "\\n"; break;
            case '\r': replacement = "\\r"; break;
            case '\t': replacement = "\\t"; break;
            default:
                if (*p < 0x20) {
                    snprintf(unicode, sizeof(unicode), "\\u%04x", (unsigned)*p);
                    replacement = unicode;
                }
                break;
        }
        const size_t need = replacement != NULL ? strlen(replacement) : 1;
        if (used + need >= cap) break;
        if (replacement != NULL) {
            memcpy(dst + used, replacement, need);
        } else {
            dst[used] = (char)*p;
        }
        used += need;
    }
    dst[used] = '\0';
}

// Fixed two-decimal formatting without float printf (the firmware avoids pulling that in).
static void format_fixed2(char *dst, size_t cap, double value) {
    long scaled = (long)(value * 100.0 + (value >= 0 ? 0.5 : -0.5));
    if (scaled < 0) {
        const long magnitude = -scaled;
        snprintf(dst, cap, "-%ld.%02ld", magnitude / 100, magnitude % 100);
    } else {
        snprintf(dst, cap, "%ld.%02ld", scaled / 100, scaled % 100);
    }
}

// Appends one complete "key":value fragment, or leaves the string unchanged if it cannot fit.
static void append_attr(char *out, size_t cap, size_t *used, bool *first, const char *fragment) {
    const int n = snprintf(out + *used, cap - *used, "%s%s", *first ? "" : ",", fragment);
    if (n > 0 && (size_t)n < cap - *used) {
        *used += (size_t)n;
        *first = false;
    } else {
        out[*used] = '\0';
    }
}

int cyd_ha_format_state_entry(const char *entity, const char *state,
                              const cyd_ha_attrs_t *attributes, char *out, size_t cap) {
    if (entity == NULL || state == NULL || out == NULL || cap == 0) return -1;
    char escaped_state[96];
    json_escape(escaped_state, sizeof(escaped_state), state);

    char attrs[448];
    size_t used = 0;
    bool first = true;
    attrs[0] = '\0';
    if (attributes != NULL) {
        if (attributes->has_friendly_name) {
            char escaped[96];
            char fragment[160];
            json_escape(escaped, sizeof(escaped), attributes->friendly_name);
            snprintf(fragment, sizeof(fragment), "\"friendly_name\":\"%s\"", escaped);
            append_attr(attrs, sizeof(attrs), &used, &first, fragment);
        }
        if (attributes->has_unit) {
            char escaped[96];
            char fragment[160];
            json_escape(escaped, sizeof(escaped), attributes->unit);
            snprintf(fragment, sizeof(fragment), "\"unit_of_measurement\":\"%s\"", escaped);
            append_attr(attrs, sizeof(attrs), &used, &first, fragment);
        }
        if (attributes->has_current_temperature) {
            char number[24];
            char fragment[64];
            format_fixed2(number, sizeof(number), attributes->current_temperature);
            snprintf(fragment, sizeof(fragment), "\"current_temperature\":%s", number);
            append_attr(attrs, sizeof(attrs), &used, &first, fragment);
        }
        if (attributes->has_brightness) {
            char fragment[64];
            snprintf(fragment, sizeof(fragment), "\"brightness\":%ld", attributes->brightness);
            append_attr(attrs, sizeof(attrs), &used, &first, fragment);
        }
        if (attributes->has_temperature) {
            char number[24];
            char fragment[64];
            format_fixed2(number, sizeof(number), attributes->temperature);
            snprintf(fragment, sizeof(fragment), "\"temperature\":%s", number);
            append_attr(attrs, sizeof(attrs), &used, &first, fragment);
        }
        if (attributes->has_min_temp) {
            char number[24];
            char fragment[64];
            format_fixed2(number, sizeof(number), attributes->min_temp);
            snprintf(fragment, sizeof(fragment), "\"min_temp\":%s", number);
            append_attr(attrs, sizeof(attrs), &used, &first, fragment);
        }
        if (attributes->has_max_temp) {
            char number[24];
            char fragment[64];
            format_fixed2(number, sizeof(number), attributes->max_temp);
            snprintf(fragment, sizeof(fragment), "\"max_temp\":%s", number);
            append_attr(attrs, sizeof(attrs), &used, &first, fragment);
        }
        if (attributes->has_target_temp_step) {
            char number[24];
            char fragment[80];
            format_fixed2(number, sizeof(number), attributes->target_temp_step);
            snprintf(fragment, sizeof(fragment), "\"target_temp_step\":%s", number);
            append_attr(attrs, sizeof(attrs), &used, &first, fragment);
        }
    }

    const int n = snprintf(out, cap, "{\"entity\":\"%s\",\"state\":\"%s\",\"attrs\":{%s}}", entity,
                           escaped_state, attrs);
    if (n < 0 || (size_t)n >= cap) return -1;
    return n;
}

// Returns true when a state was read (even if the formatted entry did not fit): the direct-entity
// caller uses this to tell "HA read failed" apart from "no rows matched".
static bool append_state_entry(const char *entity, char *out, size_t cap, size_t *used,
                               int *written) {
    char state[48];
    cyd_ha_attrs_t attrs;
    if (cyd_ha_get_state_full(entity, state, sizeof(state), &attrs) != ESP_OK) return false;
    if (*written > 0) {
        if (*used + 1 >= cap) return true;
        out[(*used)++] = ',';
        out[*used] = '\0';
    }
    const int n = cyd_ha_format_state_entry(entity, state, &attrs, out + *used, cap - *used);
    if (n < 0) {
        if (*written > 0) (*used)--;
        out[*used] = '\0';
        return true;
    }
    *used += (size_t)n;
    (*written)++;
    return true;
}

int cyd_ha_states_json(const char *entity, const char *domain, char *out, size_t cap) {
    if (out == NULL || cap < 3) return 0;
    int written = 0;
    size_t used = (size_t)snprintf(out, cap, "[");
    if (entity != NULL && entity[0] != '\0') {
        // Explicit entity: direct read, whether or not a row binds it. A failed read is reported
        // (-1) so the caller returns a structured 503 instead of a misleading empty array.
        if (!append_state_entry(entity, out, cap, &used, &written)) {
            out[0] = '\0';
            return -1;
        }
    } else {
        // No dump (I11): enumerate only the entities the current screen binds. The snapshot is
        // ~3.7 KB (sizeof(cyd_screen_t)); keeping it on the heap stops it from being reserved on
        // the 6144-byte HTTP worker stack.
        cyd_screen_t *screen = malloc(sizeof(*screen));
        if (screen != NULL) {
            cyd_model_snapshot(screen);
            for (int i = 0; i < screen->row_count && used + 2 < cap; i++) {
                const char *id = screen->rows[i].entity;
                if (id[0] == '\0') continue;
                if (!row_entity_matches(id, domain)) continue;
                append_state_entry(id, out, cap, &used, &written);
            }
            free(screen);
        }
    }
    snprintf(out + used, cap - used, "]");
    return written;
}

// The template is a compile-time constant: no request field, screen value or agent input is ever
// interpolated into it, so there is no template-injection surface. JSON's "\n" escape decodes to a
// real newline, so HA emits one "entity_id|friendly_name" line per scene.
static const char HA_SCENE_TEMPLATE_BODY[] =
    "{\"template\":\"{% for s in states.scene %}{{ s.entity_id }}|{{ s.name }}\\n{% endfor %}\"}";

int cyd_ha_parse_scene_lines(const char *text, size_t len, char *out, size_t cap) {
    if (out == NULL || cap < 3) return -1;
    if (text == NULL) len = 0;
    int written = 0;
    size_t used = (size_t)snprintf(out, cap, "[");
    size_t pos = 0;
    while (pos < len && written < HA_SCENE_MAX) {
        const char *line = text + pos;
        size_t line_len = 0;
        while (pos < len && text[pos] != '\n') {
            pos++;
            line_len++;
        }
        // Only a newline-terminated line is complete. A truncated final line is a capped capture,
        // not a scene, and is dropped rather than guessed at.
        if (pos >= len || text[pos] != '\n') break;
        pos++;
        size_t n = line_len;
        if (n > 0 && line[n - 1] == '\r') n--;
        if (n == 0) continue;

        size_t sep = 0;
        while (sep < n && line[sep] != '|') sep++;
        if (sep == n) continue;  // no separator: malformed line

        char entity[64];
        if (sep == 0 || sep >= sizeof(entity)) continue;
        memcpy(entity, line, sep);
        entity[sep] = '\0';
        if (!cyd_ha_valid_entity(entity)) continue;

        // Everything after the first '|' is the friendly name, which may itself contain '|'.
        size_t name_len = n - sep - 1;
        char name[96];
        if (name_len >= sizeof(name)) name_len = sizeof(name) - 1;
        memcpy(name, line + sep + 1, name_len);
        name[name_len] = '\0';
        char escaped_name[192];
        json_escape(escaped_name, sizeof(escaped_name), name);

        char entry[288];
        const int entry_len = snprintf(entry, sizeof(entry), "%s{\"entity\":\"%s\",\"name\":\"%s\"}",
                                       written > 0 ? "," : "", entity, escaped_name);
        // A single entry that cannot fit is skipped, never truncated into invalid JSON; the caller
        // still gets a valid array of the scenes that did fit.
        if (entry_len < 0 || (size_t)entry_len >= sizeof(entry)) continue;
        // Leave room for the closing ']' and NUL.
        if (used + (size_t)entry_len + 2 > cap) break;
        memcpy(out + used, entry, (size_t)entry_len);
        used += (size_t)entry_len;
        written++;
    }
    out[used++] = ']';
    out[used] = '\0';
    return written;
}

int cyd_ha_scenes_json(char *out, size_t cap) {
    if (out == NULL || cap < 3) return -1;
    out[0] = '\0';
    if (!s_configured) return -1;
    // Static (not stack): every HA request is serialised by s_lock and the caller blocks until the
    // worker has filled it, so one shared buffer is safe and keeps 4 KB off the HTTP worker stack.
    static char body[HA_SCENE_BODY_MAX];
    int status = 0;
    if (s_lock != NULL) xSemaphoreTake(s_lock, portMAX_DELAY);
    const esp_err_t result = request("POST", "/api/template", HA_SCENE_TEMPLATE_BODY, body,
                                     sizeof(body), &status);
    if (s_lock != NULL) xSemaphoreGive(s_lock);
    // A timeout, refused connection, allocation failure or non-2xx is a clean structured error so
    // the caller can answer 503. Only a 2xx body may be interpreted, and an empty one means "HA has
    // no scenes"; a malformed body yields the valid scenes it could parse (possibly none).
    if (result != ESP_OK || status < 200 || status >= 300) return -1;
    return cyd_ha_parse_scene_lines(body, strlen(body), out, cap);
}

static bool is_bad_state(const char *state) {
    return strcmp(state, "unavailable") == 0 || strcmp(state, "unknown") == 0;
}

static int32_t to_milli(double value) {
    return (int32_t)(value * 1000.0 + (value < 0 ? -0.5 : 0.5));
}

static void poll_once(void) {
    // Heap, not stack: `cyd_screen_t` is ~5.8 KB and this runs on the 6144-byte ha_poll task. A
    // stack snapshot fit a simple 200 path but a failed poll (e.g. a 404 for a stale bound entity)
    // adds enough to overflow and corrupt the scheduler (F15). A failed allocation just skips this
    // cycle; the next poll retries.
    cyd_screen_t *screen = malloc(sizeof(*screen));
    if (screen == NULL) {
        return;
    }
    cyd_model_snapshot(screen);
    bool changed = false;
    int polled = 0;
    for (int i = 0; i < screen->row_count && polled < 8; i++) {
        const cyd_row_t *row = &screen->rows[i];
        if (row->type == CYD_ROW_MULTI_STATUS) {
            for (int item = 0; item < row->item_count && polled < 8; item++) {
                const cyd_multi_item_t *cell = &row->multi_items[item];
                if (cell->entity[0] == '\0') continue;  // static value
                polled++;
                char value[48] = "";
                esp_err_t result;
                if (cell->attr[0] != '\0') {
                    result = cyd_ha_get_attr(cell->entity, cell->attr, value, sizeof(value));
                } else {
                    result = cyd_ha_get_state(cell->entity, value, sizeof(value));
                }
                if (result != ESP_OK) {
                    value[0] = '-';
                    value[1] = '\0';
                }
                if (cyd_model_set_row_item_value(row->id, item, value)) {
                    changed = true;
                }
            }
            continue;
        }
        if (row->type == CYD_ROW_CLIMATE) {
            if (row->entity[0] == '\0') continue;
            polled++;
            char state[48];
            cyd_ha_attrs_t attrs;
            if (cyd_ha_get_state_full(row->entity, state, sizeof(state), &attrs) != ESP_OK) {
                continue;  // keep the last good values; device_status.ha reports the outage
            }
            const int32_t current_m = attrs.has_current_temperature
                                          ? to_milli(attrs.current_temperature)
                                          : row->climate.current_value_m;
            const int32_t target_m = attrs.has_temperature ? to_milli(attrs.temperature)
                                                           : row->climate.target_value_m;
            const int32_t min_m = attrs.has_min_temp ? to_milli(attrs.min_temp) : row->min_m;
            const int32_t max_m = attrs.has_max_temp ? to_milli(attrs.max_temp) : row->max_m;
            const int32_t step_m = attrs.has_target_temp_step
                                       ? to_milli(attrs.target_temp_step)
                                       : row->step_m;
            const char *current_unit = attrs.has_unit ? attrs.unit : row->climate.current_unit;
            const char *unit = attrs.has_unit ? attrs.unit : row->unit;
            if (cyd_model_set_row_climate(row->id, current_m, current_unit, target_m, unit, min_m,
                                          max_m, step_m)) {
                changed = true;
            }
            continue;
        }
        if (row->type == CYD_ROW_DIVIDER || row->type == CYD_ROW_ACTION ||
            row->type == CYD_ROW_SCENE_BAR || row->type == CYD_ROW_MESSAGE ||
            row->entity[0] == '\0') {
            continue;
        }
        char state[48];
        if (cyd_ha_get_state(row->entity, state, sizeof(state)) != ESP_OK) {
            if (row->type == CYD_ROW_STATUS && strcmp(row->value, "-") != 0) {
                cyd_model_set_row_value(row->id, "-", CYD_TONE_ERR);
                changed = true;
            }
            polled++;
            continue;
        }
        polled++;
        if (row->type == CYD_ROW_STATUS) {
            const cyd_tone_t tone = is_bad_state(state) ? CYD_TONE_ERR : CYD_TONE_OK;
            if (strcmp(row->value, state) != 0 || row->tone != tone) {
                cyd_model_set_row_value(row->id, state, tone);
                changed = true;
            }
        } else if (row->type == CYD_ROW_TOGGLE) {
            const bool on = strcmp(state, "on") == 0;
            if (on != row->on) {
                cyd_model_set_row_on(row->id, on);
                changed = true;
            }
        }
    }
    free(screen);
    if (changed) {
        cyd_ui_sync(false);
    }
}

#if defined(CYD_HA_HOST_TEST)
void cyd_ha_test_poll_once(void) {
    poll_once();
}
#endif

static void poll_task(void *arg) {
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(3000));
    for (;;) {
        poll_once();
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

static bool s_poll_started;

static void poll_start_once(void) {
    if (!s_configured || s_poll_started) return;
    s_poll_started = xTaskCreate(poll_task, "ha_poll", 6144, NULL, 2, NULL) != 0;
}

void cyd_ha_poll_start(void) {
    poll_start_once();
}

cyd_ha_config_t cyd_ha_config_get(void) {
    cyd_ha_config_t config;
    memset(&config, 0, sizeof(config));
    if (s_lock != NULL) xSemaphoreTake(s_lock, portMAX_DELAY);
    snprintf(config.url, sizeof(config.url), "%s", s_base_url);
    config.configured = s_configured;
    config.has_token = s_token[0] != '\0';
    if (s_lock != NULL) xSemaphoreGive(s_lock);
    return config;
}

cyd_ha_config_result_t cyd_ha_config_set(const char *url, const char *token) {
    cyd_ha_config_result_t result;
    memset(&result, 0, sizeof(result));

    if (url == NULL && token == NULL) {
        // Nothing to change: report the effective configuration.
        const cyd_ha_config_t current = cyd_ha_config_get();
        result.ok = true;
        snprintf(result.url, sizeof(result.url), "%s", current.url);
        result.has_token = current.has_token;
        return result;
    }

    if (url != NULL) {
        const char *problem = cyd_ha_url_problem(url);
        if (problem != NULL) {
            snprintf(result.error, sizeof(result.error), "%s", problem);
            return result;
        }
    }
    if (token != NULL) {
        const char *problem = cyd_ha_token_problem(token);
        if (problem != NULL) {
            snprintf(result.error, sizeof(result.error), "%s", problem);
            return result;
        }
    }

    // Changing the endpoint must not forward the stored token to a new host: an agent with the
    // device token could otherwise repoint `url` at a host it controls and receive the HA token on
    // the next poll. Require the token in the same call when the URL actually changes.
    if (url != NULL && token == NULL && s_token[0] != '\0' && strcmp(url, s_base_url) != 0) {
        snprintf(result.error, sizeof(result.error),
                 "token is required when changing the url");
        return result;
    }

    if (!save_config(url, token)) {
        snprintf(result.error, sizeof(result.error),
                 "could not store home assistant configuration");
        return result;
    }

    if (s_lock == NULL) s_lock = xSemaphoreCreateMutex();
    if (s_lock != NULL) xSemaphoreTake(s_lock, portMAX_DELAY);
    s_configured = load_config();
    s_up = false;
    snprintf(result.url, sizeof(result.url), "%s", s_base_url);
    result.has_token = s_token[0] != '\0';
    if (s_lock != NULL) xSemaphoreGive(s_lock);

    result.ok = true;
    // A device that was unconfigured at boot starts polling now that it has credentials.
    poll_start_once();
    return result;
}
