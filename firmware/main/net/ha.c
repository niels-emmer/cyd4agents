#include "ha.h"

#include <stdio.h>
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

static char s_base_url[97];
static char s_token[257];
static bool s_configured;
static volatile bool s_up;
static SemaphoreHandle_t s_lock;

static bool load_config(void) {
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

static esp_err_t request(const char *method, const char *path, const char *body, char *out,
                         size_t out_cap, int *status_out) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (out != NULL && out_cap > 0) out[0] = '\0';
    char url[200];
    snprintf(url, sizeof(url), "%s%s", s_base_url, path);
    char auth[300];
    snprintf(auth, sizeof(auth), "Bearer %s", s_token);

    esp_http_client_config_t config = {
        .url = url,
        .timeout_ms = HA_TIMEOUT_MS,
        .method = strcmp(method, "POST") == 0 ? HTTP_METHOD_POST : HTTP_METHOD_GET,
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
    if (result == ESP_OK && status >= 200 && status < 300 && out != NULL && out_cap > 1) {
        const int length = esp_http_client_read_response(client, out, (int)out_cap - 1);
        if (length > 0) {
            out[length] = '\0';
        }
    }
    esp_http_client_cleanup(client);
    if (result == ESP_OK) {
        s_up = status >= 200 && status < 300;
    } else {
        s_up = false;
    }
    if (status_out != NULL) *status_out = status;
    if (result != ESP_OK) {
        ESP_LOGW(TAG, "%s %s failed: %s", method, path, esp_err_to_name(result));
    } else if (status < 200 || status >= 300) {
        ESP_LOGW(TAG, "%s %s -> HTTP %d", method, path, status);
    }
    return result;
}

esp_err_t cyd_ha_call(const char *domain, const char *service, const char *entity_id,
                      const char *data_json) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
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

static bool parse_state(const char *json, char *state, size_t cap) {
    cyd_json_t cursor;
    cyd_json_init(&cursor, json, strlen(json));
    if (!cyd_json_eat(&cursor, '{')) return false;
    if (cyd_json_eat(&cursor, '}')) return false;
    do {
        char name[32];
        if (!cyd_json_member(&cursor, name, sizeof(name))) return false;
        if (strcmp(name, "state") == 0) {
            return cyd_json_string(&cursor, state, cap);
        }
        if (!cyd_json_skip(&cursor)) return false;
    } while (cyd_json_eat(&cursor, ','));
    return false;
}

esp_err_t cyd_ha_get_state(const char *entity_id, char *state, size_t state_cap) {
    if (!s_configured) return ESP_ERR_INVALID_STATE;
    char path[128];
    snprintf(path, sizeof(path), "/api/states/%s", entity_id);
    // Static (not stack): this runs on the 6 KB HTTP task, and every HA request is serialised by
    // s_lock, so one shared response buffer is safe and saves 2 KB of stack.
    static char body[HA_BODY_MAX];
    if (s_lock != NULL) xSemaphoreTake(s_lock, portMAX_DELAY);
    const esp_err_t result = request("GET", path, NULL, body, sizeof(body), NULL);
    if (s_lock != NULL) xSemaphoreGive(s_lock);
    if (result != ESP_OK) return result;
    return parse_state(body, state, state_cap) ? ESP_OK : ESP_ERR_INVALID_RESPONSE;
}

static bool row_entity_matches(const char *entity, const char *domain) {
    if (entity == NULL || entity[0] == '\0') return false;
    if (domain == NULL || domain[0] == '\0') return true;
    const size_t len = strlen(domain);
    return strncmp(entity, domain, len) == 0 && entity[len] == '.';
}

int cyd_ha_states_json(const char *entity, const char *domain, char *out, size_t cap) {
    cyd_screen_t screen;
    cyd_model_snapshot(&screen);
    int written = 0;
    size_t used = (size_t)snprintf(out, cap, "[");
    for (int i = 0; i < screen.row_count && used + 64 < cap; i++) {
        const char *id = screen.rows[i].entity;
        if (id[0] == '\0') continue;
        if (entity != NULL && entity[0] != '\0' && strcmp(entity, id) != 0) continue;
        if ((entity == NULL || entity[0] == '\0') && !row_entity_matches(id, domain)) continue;
        char state[48];
        if (cyd_ha_get_state(id, state, sizeof(state)) != ESP_OK) continue;
        used += (size_t)snprintf(out + used, cap - used, "%s{\"entity\":\"%s\",\"state\":\"%s\"}",
                                 written > 0 ? "," : "", id, state);
        written++;
    }
    snprintf(out + used, cap - used, "]");
    return written;
}

int cyd_ha_scenes_json(char *out, size_t cap) {
    cyd_screen_t screen;
    cyd_model_snapshot(&screen);
    int written = 0;
    size_t used = (size_t)snprintf(out, cap, "[");
    for (int i = 0; i < screen.row_count && used + 64 < cap; i++) {
        const cyd_row_t *row = &screen.rows[i];
        if (row->type != CYD_ROW_ACTION || row->action.kind != CYD_ACTION_HA_SCENE) continue;
        if (row->action.entity[0] == '\0') continue;
        used += (size_t)snprintf(out + used, cap - used, "%s{\"entity\":\"%s\",\"name\":\"%s\"}",
                                 written > 0 ? "," : "", row->action.entity, row->label);
        written++;
    }
    snprintf(out + used, cap - used, "]");
    return written;
}

static bool is_bad_state(const char *state) {
    return strcmp(state, "unavailable") == 0 || strcmp(state, "unknown") == 0;
}

static void poll_once(void) {
    cyd_screen_t screen;
    cyd_model_snapshot(&screen);
    bool changed = false;
    int polled = 0;
    for (int i = 0; i < screen.row_count && polled < 8; i++) {
        const cyd_row_t *row = &screen.rows[i];
        if (row->type == CYD_ROW_DIVIDER || row->type == CYD_ROW_ACTION || row->entity[0] == '\0') {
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
    if (changed) {
        cyd_ui_sync(false);
    }
}

static void poll_task(void *arg) {
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(3000));
    for (;;) {
        poll_once();
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

void cyd_ha_poll_start(void) {
    if (!s_configured) return;
    xTaskCreate(poll_task, "ha_poll", 6144, NULL, 2, NULL);
}
