#include "ha.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#if !defined(CYD_HA_HOST_TEST)
#include "freertos/queue.h"
#endif
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "entity.h"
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
// cyd_ha_states_json() returns the entry count (>= 0) or one of these distinct failures:
//   -1  an explicitly requested entity could not be read (HA unreachable or invalid response)
//   -2  the bound-entity screen snapshot could not be allocated (out of memory)
// The two are kept separate so the caller can answer a memory refusal with its own message instead
// of reporting HA as unreachable.
#define HA_STATES_ERR_READ (-1)
#define HA_STATES_ERR_OOM (-2)

static char s_base_url[97];
// 512 characters: a real HA long-lived JWT is ~200, but the browser setup form and `ha_config_set`
// both advertise a 512-byte ceiling, so the store must actually hold one.
static char s_token[513];
static bool s_configured;
static volatile bool s_up;
static SemaphoreHandle_t s_lock;
// Guards s_base_url/s_token/s_configured only. do_http snapshots the endpoint under this lock and
// releases it before the network call, so a runtime ha_config_set can never race an in-flight
// request (and a queued tap cannot be torn by a concurrent config change). It is deliberately
// separate from s_lock: a blocking request holds s_lock while it waits for the worker, so the worker
// must never take s_lock.
static SemaphoreHandle_t s_config_lock;
// Shared /api/states response buffer: every HA request is serialised by the single ha_http worker,
// so one buffer is safe and keeps 2 KB off both the HTTP worker and the poller's stack.
static char s_state_body[HA_BODY_MAX];
// The POST /api/template response capture (scenes and entities) is deliberately NOT a permanent
// static: it is 4 KB used only by ha_scenes/ha_entities, so each call allocates it for the duration
// of the request and frees it afterwards (a failed allocation is the existing -1 structured error,
// never an empty list). Requests are serialised by s_lock, so two captures never coexist.
#if defined(CYD_HA_HOST_TEST)
// Test-only: force the bound-entity snapshot allocation in cyd_ha_states_json() to fail (M8 mapping
// test), and the per-call /api/template capture in ha_scenes/ha_entities to fail (H3 test).
static bool s_test_fail_states_snapshot;
static bool s_test_fail_template_alloc;
#endif

static void config_lock_init(void) {
    if (s_config_lock == NULL) {
        s_config_lock = xSemaphoreCreateMutex();
    }
}

static void config_lock_take(void) {
    if (s_config_lock != NULL) xSemaphoreTake(s_config_lock, portMAX_DELAY);
}

static void config_lock_give(void) {
    if (s_config_lock != NULL) xSemaphoreGive(s_config_lock);
}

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
    config_lock_init();
    config_lock_take();
    s_configured = load_config();
    config_lock_give();
    if (!s_configured) {
        ESP_LOGW(TAG, "not configured (serial: CYDHA <base-url> <long-lived-token>)");
        return;
    }
    // Boot-time only: no worker or HTTP task exists yet, so reading the URL without the config lock
    // is safe. Logging the URL is intended; the token is never logged.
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
    // Snapshot the endpoint under the config lock, then release it: a concurrent ha_config_set must
    // never tear this request, and the lock is never held across the network call.
    char url[256];
    char auth[528];
    config_lock_take();
    snprintf(url, sizeof(url), "%s%s", s_base_url, path);
    snprintf(auth, sizeof(auth), "Bearer %s", s_token);
    config_lock_give();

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

// Builds the request pieces once, so the blocking tool path and the fire-and-forget tap path send
// byte-identical requests (`data_json` may be NULL or an object).
static void build_service_path(char *path, size_t cap, const char *domain, const char *service) {
    snprintf(path, cap, "/api/services/%s/%s", domain, service);
}

static void build_service_body(char *body, size_t cap, const char *entity_id,
                               const char *data_json) {
    if (data_json != NULL && data_json[0] == '{') {
        const size_t entity_len = entity_id != NULL ? strlen(entity_id) : 0;
        const size_t head = (size_t)snprintf(body, cap, "{\"entity_id\":\"%s\",",
                                             entity_id != NULL ? entity_id : "");
        const size_t data_len = strlen(data_json);
        // A bare "{}" carries no data; merging it would leave a trailing comma, so fall through to
        // the entity-only body instead.
        if (data_len > 2 && head + data_len + 1 < cap) {
            // Skip the data object's leading '{' and close ours with its trailing '}'.
            memcpy(body + head, data_json + 1, data_len - 2);
            body[head + data_len - 2] = '}';
            body[head + data_len - 1] = '\0';
        } else if (entity_len > 0) {
            snprintf(body, cap, "{\"entity_id\":\"%s\"}", entity_id);
        }
    } else if (entity_id != NULL) {
        snprintf(body, cap, "{\"entity_id\":\"%s\"}", entity_id);
    } else {
        snprintf(body, cap, "{}");
    }
}

// Forward declaration: json_escape() is defined below with the JSON formatters.
static void json_escape(char *dst, size_t cap, const char *src);

// Builds the HA event request once, for the fire-and-forget tap path.
static void build_event_path(char *path, size_t cap, const char *event) {
    snprintf(path, cap, "/api/events/%s", event);
}

static void build_event_body(char *body, size_t cap, const char *data) {
    if (data != NULL && data[0] != '\0') {
        // Worst case is 6 bytes per input byte (\u00XX for a control char); a 40-char payload
        // therefore never truncates mid-escape and the body is always valid JSON.
        char escaped[CYD_DATA_LEN * 6];
        json_escape(escaped, sizeof(escaped), data);
        snprintf(body, cap, "{\"data\":\"%s\"}", escaped);
    } else {
        snprintf(body, cap, "{}");
    }
}

static bool valid_call_args(const char *domain, const char *service, const char *entity_id) {
    if (!cyd_ha_valid_name(domain) || !cyd_ha_valid_name(service)) {
        return false;
    }
    if (entity_id != NULL && entity_id[0] != '\0' && !cyd_ha_valid_entity(entity_id)) {
        return false;
    }
    return true;
}

typedef struct {
    esp_err_t result;
    int status;
} ha_result_t;

#if defined(CYD_HA_HOST_TEST)
// Host build: no scheduler and no worker task, so `request` runs inline. The asynchronous tap path
// is a tiny array-backed queue drained explicitly by the tests, which keeps the dispatch contract
// (enqueue does no I/O, a failure maps to a toast) host-testable without FreeRTOS queues.
#define HA_HOST_QUEUE_LEN 4

typedef struct {
    char path[128];
    char body[512];
    const char *fail_toast;
} ha_host_job_t;

static ha_host_job_t s_host_queue[HA_HOST_QUEUE_LEN];
static int s_host_head;
static int s_host_count;

static esp_err_t request(const char *method, const char *path, const char *body, char *out,
                         size_t out_cap, int *status_out) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    return do_http(method, path, body, out, out_cap, status_out);
}

esp_err_t cyd_ha_call_async(const char *domain, const char *service, const char *entity_id,
                            const char *data_json, const char *fail_toast) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!valid_call_args(domain, service, entity_id)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_host_count >= HA_HOST_QUEUE_LEN) {
        return ESP_ERR_TIMEOUT;
    }
    ha_host_job_t *job = &s_host_queue[(s_host_head + s_host_count) % HA_HOST_QUEUE_LEN];
    build_service_path(job->path, sizeof(job->path), domain, service);
    build_service_body(job->body, sizeof(job->body), entity_id, data_json);
    job->fail_toast = fail_toast;
    s_host_count++;
    return ESP_OK;
}

esp_err_t cyd_ha_event_async(const char *event, const char *data, const char *fail_toast) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (event == NULL || !cyd_ha_valid_name(event)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (data != NULL && strlen(data) >= CYD_DATA_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_host_count >= HA_HOST_QUEUE_LEN) {
        return ESP_ERR_TIMEOUT;
    }
    ha_host_job_t *job = &s_host_queue[(s_host_head + s_host_count) % HA_HOST_QUEUE_LEN];
    build_event_path(job->path, sizeof(job->path), event);
    build_event_body(job->body, sizeof(job->body), data);
    job->fail_toast = fail_toast;
    s_host_count++;
    return ESP_OK;
}

int cyd_ha_test_async_pending(void) {
    return s_host_count;
}

esp_err_t cyd_ha_test_async_run_one(void) {
    if (s_host_count <= 0) {
        return ESP_ERR_INVALID_STATE;
    }
    const ha_host_job_t job = s_host_queue[s_host_head];
    s_host_head = (s_host_head + 1) % HA_HOST_QUEUE_LEN;
    s_host_count--;
    const esp_err_t result =
        do_http("POST", job.path, job.body[0] != '\0' ? job.body : NULL, NULL, 0, NULL);
    if (result != ESP_OK && job.fail_toast != NULL) {
        cyd_ui_toast_async(job.fail_toast, CYD_TONE_ERR);
    }
    return result;
}

void cyd_ha_test_async_reset(void) {
    s_host_head = 0;
    s_host_count = 0;
}

// Test-only: install a valid configuration without touching NVS (which the host stub rejects).
void cyd_ha_test_set(const char *url, const char *token) {
    config_lock_init();
    config_lock_take();
    snprintf(s_base_url, sizeof(s_base_url), "%s", url != NULL ? url : "");
    snprintf(s_token, sizeof(s_token), "%s", token != NULL ? token : "");
    s_configured = s_base_url[0] != '\0' && s_token[0] != '\0';
    config_lock_give();
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }
    s_up = false;
}
#else
// --- dedicated HA worker task + bounded job queue ------------------------------------------------
//
// Every HA HTTP request runs here, on an 8 KB stack, so no caller (the 6144-byte esp_http_server
// worker, the poller, or the LVGL task) carries the esp_http_client stack. Callers hand over a
// self-contained job through a bounded queue; the worker serialises them in FIFO order.
//
// Two producers:
//   * blocking tool/poller calls (request()) attach a completion semaphore and wait for the result;
//   * a tap (cyd_ha_call_async()) copies the intended service call into the job and returns at once,
//     so the LVGL task never holds its lock across a network call. The job owns every string, so a
//     screen change or row teardown while it is queued cannot invalidate it.
//
// One blocking request is in flight at a time (callers take s_lock), so a single s_done semaphore is
// enough. The queue is bounded (HA_QUEUE_LEN): a full queue drops a tap (logged) and makes a
// blocking caller fail fast rather than park an HTTP worker indefinitely.
//
// The network call is bounded by HA_TIMEOUT_MS (connect + read); connection refused and an
// unreachable host return promptly, and DNS of a literal IP does not block. A hostname that does
// not resolve is still bounded by the lwip resolver.
#define HA_WORKER_STACK 8192
#define HA_WORKER_PRIO (tskIDLE_PRIORITY + 4)
#define HA_QUEUE_LEN 4
#define HA_SYNC_SEND_MS 1000
#define HA_JOB_PATH_MAX 128
#define HA_JOB_BODY_MAX 512

typedef struct {
    bool post;
    char path[HA_JOB_PATH_MAX];
    char body[HA_JOB_BODY_MAX];
    char *out;
    size_t out_cap;
    ha_result_t *result;    // NULL for a fire-and-forget tap
    const char *fail_toast; // rodata literal; NULL for a silent failure
} ha_job_t;

static QueueHandle_t s_jobs;
static SemaphoreHandle_t s_done;  // worker -> blocking caller
static bool s_worker;

static void ha_worker_task(void *arg) {
    (void)arg;
    ha_job_t job;
    for (;;) {
        if (xQueueReceive(s_jobs, &job, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        const esp_err_t result =
            do_http(job.post ? "POST" : "GET", job.path, job.body[0] != '\0' ? job.body : NULL,
                    job.out, job.out_cap, job.result != NULL ? &job.result->status : NULL);
        if (job.result != NULL) {
            job.result->result = result;
        }
        if (result != ESP_OK && job.fail_toast != NULL) {
            // The worker is not the LVGL task: defer the toast rather than touching LVGL here.
            cyd_ui_toast_async(job.fail_toast, CYD_TONE_ERR);
        }
        if (job.result != NULL && s_done != NULL) {
            xSemaphoreGive(s_done);
        }
    }
}

static bool ensure_worker(void) {
    if (s_worker) {
        return true;
    }
    if (s_jobs == NULL) s_jobs = xQueueCreate(HA_QUEUE_LEN, sizeof(ha_job_t));
    if (s_done == NULL) s_done = xSemaphoreCreateBinary();
    if (s_jobs == NULL || s_done == NULL) {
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
    ha_job_t job;
    memset(&job, 0, sizeof(job));
    job.post = strcmp(method, "POST") == 0;
    snprintf(job.path, sizeof(job.path), "%s", path);
    if (body != NULL) {
        snprintf(job.body, sizeof(job.body), "%s", body);
    }
    job.out = out;
    job.out_cap = out_cap;
    ha_result_t result = {.result = ESP_FAIL, .status = 0};
    job.result = &result;
    if (xQueueSend(s_jobs, &job, pdMS_TO_TICKS(HA_SYNC_SEND_MS)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    // Blocking here is safe: the worker's esp_http_client call is bounded by HA_TIMEOUT_MS, and
    // s_lock already serialises blocking callers, so one s_done semaphore is enough.
    if (xSemaphoreTake(s_done, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }
    if (status_out != NULL) *status_out = result.status;
    return result.result;
}

esp_err_t cyd_ha_call_async(const char *domain, const char *service, const char *entity_id,
                            const char *data_json, const char *fail_toast) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!valid_call_args(domain, service, entity_id)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!ensure_worker()) {
        return ESP_ERR_NO_MEM;
    }
    ha_job_t job;
    memset(&job, 0, sizeof(job));
    job.post = true;
    build_service_path(job.path, sizeof(job.path), domain, service);
    build_service_body(job.body, sizeof(job.body), entity_id, data_json);
    job.fail_toast = fail_toast;
    // Non-blocking: a tap must never wait on the network or on a full queue. Dropping the newest
    // action under overload is better than stalling the LVGL task.
    if (xQueueSend(s_jobs, &job, 0) != pdTRUE) {
        ESP_LOGW(TAG, "action queue full; dropped %s.%s", domain, service);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}

esp_err_t cyd_ha_event_async(const char *event, const char *data, const char *fail_toast) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (event == NULL || !cyd_ha_valid_name(event)) {
        return ESP_ERR_INVALID_ARG;
    }
    if (data != NULL && strlen(data) >= CYD_DATA_LEN) {
        return ESP_ERR_INVALID_ARG;
    }
    if (!ensure_worker()) {
        return ESP_ERR_NO_MEM;
    }
    ha_job_t job;
    memset(&job, 0, sizeof(job));
    job.post = true;
    build_event_path(job.path, sizeof(job.path), event);
    build_event_body(job.body, sizeof(job.body), data);
    job.fail_toast = fail_toast;
    if (xQueueSend(s_jobs, &job, 0) != pdTRUE) {
        ESP_LOGW(TAG, "action queue full; dropped event %s", event);
        return ESP_ERR_TIMEOUT;
    }
    return ESP_OK;
}
#endif

esp_err_t cyd_ha_call(const char *domain, const char *service, const char *entity_id,
                      const char *data_json) {
    if (!s_configured) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!valid_call_args(domain, service, entity_id)) {
        return ESP_ERR_INVALID_ARG;
    }
    char path[96];
    build_service_path(path, sizeof(path), domain, service);
    char body[512];
    build_service_body(body, sizeof(body), entity_id, data_json);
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
        if (!cyd_json_member(&cursor, name, sizeof(name))) break;
        if (strcmp(name, "state") == 0) {
            if (!cyd_json_string(&cursor, state, state_cap)) return false;
            have_state = true;
        } else if (strcmp(name, "attributes") == 0) {
            // A large attributes object (a WLED light's effect list, for example) can exceed the
            // 2 KB capture. `state` is what an entity/status row needs and it precedes attributes,
            // so a truncated or malformed tail keeps the state instead of failing the whole read.
            if (attributes != NULL) {
                if (!parse_attributes(&cursor, attributes)) break;
            } else if (!cyd_json_skip(&cursor)) {
                break;
            }
        } else if (!cyd_json_skip(&cursor)) {
            break;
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

// Appends one complete ",key":value fragment to `out` at *used. Returns false when it does not fit,
// so the caller can refuse the whole entry instead of emitting an object that silently lacks a
// later attribute. The caller rewinds `out` to the entry start on a refusal, so any bytes written
// past the terminator are harmless.
static bool append_attr_to(char *out, size_t cap, size_t *used, bool *first,
                           const char *fragment) {
    if (*used >= cap) return false;
    const int n = snprintf(out + *used, cap - *used, "%s%s", *first ? "" : ",", fragment);
    if (n <= 0 || (size_t)n >= cap - *used) return false;
    *used += (size_t)n;
    *first = false;
    return true;
}

int cyd_ha_format_state_entry(const char *entity, const char *state,
                              const cyd_ha_attrs_t *attributes, char *out, size_t cap) {
    if (entity == NULL || state == NULL || out == NULL || cap == 0) return -1;
    char escaped_state[96];
    json_escape(escaped_state, sizeof(escaped_state), state);

    // Build the whole object directly in `out`. There is no intermediate fixed-size attribute buffer
    // whose budget could silently omit a later attribute (L7): an entry either carries every present
    // attribute or it is refused (-1) and the caller drops it, never a valid-but-incomplete object.
    // The entry stays bounded by `cap` (the 4 KB tool result); the worst-case attribute set is
    // ~386 B, so a real entry is far inside that bound.
    const int head = snprintf(out, cap, "{\"entity\":\"%s\",\"state\":\"%s\",\"attrs\":{", entity,
                              escaped_state);
    if (head < 0 || (size_t)head >= cap) return -1;
    size_t used = (size_t)head;
    bool first = true;
    if (attributes != NULL) {
        if (attributes->has_friendly_name) {
            char escaped[96];
            char fragment[160];
            json_escape(escaped, sizeof(escaped), attributes->friendly_name);
            snprintf(fragment, sizeof(fragment), "\"friendly_name\":\"%s\"", escaped);
            if (!append_attr_to(out, cap, &used, &first, fragment)) return -1;
        }
        if (attributes->has_unit) {
            char escaped[96];
            char fragment[160];
            json_escape(escaped, sizeof(escaped), attributes->unit);
            snprintf(fragment, sizeof(fragment), "\"unit_of_measurement\":\"%s\"", escaped);
            if (!append_attr_to(out, cap, &used, &first, fragment)) return -1;
        }
        if (attributes->has_current_temperature) {
            char number[24];
            char fragment[64];
            format_fixed2(number, sizeof(number), attributes->current_temperature);
            snprintf(fragment, sizeof(fragment), "\"current_temperature\":%s", number);
            if (!append_attr_to(out, cap, &used, &first, fragment)) return -1;
        }
        if (attributes->has_brightness) {
            char fragment[64];
            snprintf(fragment, sizeof(fragment), "\"brightness\":%ld", attributes->brightness);
            if (!append_attr_to(out, cap, &used, &first, fragment)) return -1;
        }
        if (attributes->has_temperature) {
            char number[24];
            char fragment[64];
            format_fixed2(number, sizeof(number), attributes->temperature);
            snprintf(fragment, sizeof(fragment), "\"temperature\":%s", number);
            if (!append_attr_to(out, cap, &used, &first, fragment)) return -1;
        }
        if (attributes->has_min_temp) {
            char number[24];
            char fragment[64];
            format_fixed2(number, sizeof(number), attributes->min_temp);
            snprintf(fragment, sizeof(fragment), "\"min_temp\":%s", number);
            if (!append_attr_to(out, cap, &used, &first, fragment)) return -1;
        }
        if (attributes->has_max_temp) {
            char number[24];
            char fragment[64];
            format_fixed2(number, sizeof(number), attributes->max_temp);
            snprintf(fragment, sizeof(fragment), "\"max_temp\":%s", number);
            if (!append_attr_to(out, cap, &used, &first, fragment)) return -1;
        }
        if (attributes->has_target_temp_step) {
            char number[24];
            char fragment[80];
            format_fixed2(number, sizeof(number), attributes->target_temp_step);
            snprintf(fragment, sizeof(fragment), "\"target_temp_step\":%s", number);
            if (!append_attr_to(out, cap, &used, &first, fragment)) return -1;
        }
    }

    const int close = snprintf(out + used, cap - used, "}}");
    if (close < 0 || (size_t)close >= cap - used) return -1;
    used += (size_t)close;
    return (int)used;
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
            return HA_STATES_ERR_READ;
        }
    } else {
        // No dump (I11): enumerate only the entities the current screen binds. The snapshot is
        // ~3.7 KB (sizeof(cyd_screen_t)); keeping it on the heap stops it from being reserved on
        // the 6144-byte HTTP worker stack. A failed allocation is reported distinctly (M8) so the
        // caller can answer a memory refusal, instead of an empty array that reads as "no bound
        // entities".
#if defined(CYD_HA_HOST_TEST)
        cyd_screen_t *screen = s_test_fail_states_snapshot ? NULL : malloc(sizeof(*screen));
#else
        cyd_screen_t *screen = malloc(sizeof(*screen));
#endif
        if (screen == NULL) {
            out[0] = '\0';
            return HA_STATES_ERR_OOM;
        }
        cyd_model_snapshot(screen);
        for (int i = 0; i < screen->row_count && used + 2 < cap; i++) {
            const char *id = screen->rows[i].entity;
            if (id[0] == '\0') continue;
            if (!row_entity_matches(id, domain)) continue;
            append_state_entry(id, out, cap, &used, &written);
        }
        free(screen);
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
    // The 4 KB capture is allocated for this call only (H3): it is idle the rest of the time, and
    // ha_scenes is heap-guarded. Requests are serialised by s_lock, so one capture is in flight at a
    // time. A failed allocation is the existing -1 structured error, never an empty list.
#if defined(CYD_HA_HOST_TEST)
    char *body = s_test_fail_template_alloc ? NULL : malloc(HA_SCENE_BODY_MAX);
#else
    char *body = malloc(HA_SCENE_BODY_MAX);
#endif
    if (body == NULL) return -1;
    int status = 0;
    if (s_lock != NULL) xSemaphoreTake(s_lock, portMAX_DELAY);
    const esp_err_t result =
        request("POST", "/api/template", HA_SCENE_TEMPLATE_BODY, body, HA_SCENE_BODY_MAX, &status);
    if (s_lock != NULL) xSemaphoreGive(s_lock);
    // A timeout, refused connection, allocation failure or non-2xx is a clean structured error so
    // the caller can answer 503. Only a 2xx body may be interpreted, and an empty one means "HA has
    // no scenes"; a malformed body yields the valid scenes it could parse (possibly none).
    if (result != ESP_OK || status < 200 || status >= 300) {
        free(body);
        return -1;
    }
    const int written = cyd_ha_parse_scene_lines(body, strlen(body), out, cap);
    free(body);
    return written;
}

// --- entity discovery ---------------------------------------------------------------------------
//
// One fixed template per whitelisted domain, each a compile-time constant. The caller supplies only
// a domain that is looked up in this table, so no request or screen value ever reaches the template
// (same injection-free shape as D15). `{{ s.state }}` rides along on the same request: one capture
// answers id, name and live state, and the sheet's poller then keeps it fresh.
typedef struct {
    const char *domain;
    const char *body;
} ha_entity_template_t;

#define HA_ENTITY_TEMPLATE(d)                                                                    \
    "{\"template\":\"{% for s in states." d " %}{{ s.entity_id }}|{{ s.state }}|{{ s.name }}\\" \
    "n{% endfor %}\"}"

static const ha_entity_template_t HA_ENTITY_TEMPLATES[] = {
    {"light", HA_ENTITY_TEMPLATE("light")},
    {"switch", HA_ENTITY_TEMPLATE("switch")},
    {"fan", HA_ENTITY_TEMPLATE("fan")},
    {"cover", HA_ENTITY_TEMPLATE("cover")},
    {"lock", HA_ENTITY_TEMPLATE("lock")},
    {"media_player", HA_ENTITY_TEMPLATE("media_player")},
    {"vacuum", HA_ENTITY_TEMPLATE("vacuum")},
    {"scene", HA_ENTITY_TEMPLATE("scene")},
    {"select", HA_ENTITY_TEMPLATE("select")},
    {"input_select", HA_ENTITY_TEMPLATE("input_select")},
    {"number", HA_ENTITY_TEMPLATE("number")},
    {"input_number", HA_ENTITY_TEMPLATE("input_number")},
};

static const char *entity_template_body(const char *domain) {
    for (size_t i = 0; i < sizeof(HA_ENTITY_TEMPLATES) / sizeof(HA_ENTITY_TEMPLATES[0]); i++) {
        if (strcmp(HA_ENTITY_TEMPLATES[i].domain, domain) == 0) {
            return HA_ENTITY_TEMPLATES[i].body;
        }
    }
    return NULL;
}

int cyd_ha_parse_entity_lines(const char *text, size_t len, int limit, char *out, size_t cap) {
    if (out == NULL || cap < 3) return -1;
    if (limit <= 0 || limit > HA_SCENE_MAX) limit = HA_SCENE_MAX;
    if (text == NULL) len = 0;
    int written = 0;
    size_t used = (size_t)snprintf(out, cap, "[");
    size_t pos = 0;
    while (pos < len && written < limit) {
        const char *line = text + pos;
        size_t line_len = 0;
        while (pos < len && text[pos] != '\n') {
            pos++;
            line_len++;
        }
        // A final line without a newline is a capped capture, not a complete entry.
        if (pos >= len || text[pos] != '\n') break;
        pos++;
        size_t n = line_len;
        if (n > 0 && line[n - 1] == '\r') n--;
        if (n == 0) continue;

        size_t sep = 0;
        while (sep < n && line[sep] != '|') sep++;
        if (sep == n) continue;
        char entity[64];
        if (sep == 0 || sep >= sizeof(entity)) continue;
        memcpy(entity, line, sep);
        entity[sep] = '\0';
        if (!cyd_ha_valid_entity(entity)) continue;

        // <entity>|<state>|<name>. A name may itself contain '|', so it is everything after the
        // second separator. A two-field line (the original scene template shape) still parses.
        size_t state_start = sep + 1;
        size_t sep2 = state_start;
        while (sep2 < n && line[sep2] != '|') sep2++;
        char state[48] = "";
        size_t name_start = state_start;
        if (sep2 < n) {
            size_t state_len = sep2 - state_start;
            if (state_len >= sizeof(state)) state_len = sizeof(state) - 1;
            memcpy(state, line + state_start, state_len);
            state[state_len] = '\0';
            name_start = sep2 + 1;
        }
        // Trim a trailing state newline already handled; state text is HA-controlled but JSON-escaped.
        char name[96];
        size_t name_len = n - name_start;
        if (name_len >= sizeof(name)) name_len = sizeof(name) - 1;
        memcpy(name, line + name_start, name_len);
        name[name_len] = '\0';
        char escaped_name[192];
        char escaped_state[96];
        json_escape(escaped_name, sizeof(escaped_name), name);
        json_escape(escaped_state, sizeof(escaped_state), state);

        char entry[384];
        const int entry_len =
            snprintf(entry, sizeof(entry),
                     "%s{\"entity\":\"%s\",\"name\":\"%s\",\"state\":\"%s\"}",
                     written > 0 ? "," : "", entity, escaped_name, escaped_state);
        if (entry_len < 0 || (size_t)entry_len >= sizeof(entry)) continue;
        if (used + (size_t)entry_len + 2 > cap) break;
        memcpy(out + used, entry, (size_t)entry_len);
        used += (size_t)entry_len;
        written++;
    }
    out[used++] = ']';
    out[used] = '\0';
    return written;
}

int cyd_ha_entities_json(const char *domain, int limit, char *out, size_t cap) {
    if (out == NULL || cap < 3) return -1;
    out[0] = '\0';
    if (!s_configured) return -1;
    if (domain == NULL || !cyd_entity_domain_allowed(domain)) return -1;
    const char *template_body = entity_template_body(domain);
    if (template_body == NULL) return -1;
    // Same per-call 4 KB capture as ha_scenes (H3), freed on every path; a failed allocation is the
    // existing -1 structured error. The template itself stays a compile-time constant (D15).
#if defined(CYD_HA_HOST_TEST)
    char *body = s_test_fail_template_alloc ? NULL : malloc(HA_SCENE_BODY_MAX);
#else
    char *body = malloc(HA_SCENE_BODY_MAX);
#endif
    if (body == NULL) return -1;
    int status = 0;
    if (s_lock != NULL) xSemaphoreTake(s_lock, portMAX_DELAY);
    const esp_err_t result =
        request("POST", "/api/template", template_body, body, HA_SCENE_BODY_MAX, &status);
    if (s_lock != NULL) xSemaphoreGive(s_lock);
    if (result != ESP_OK || status < 200 || status >= 300) {
        free(body);
        return -1;
    }
    const int written = cyd_ha_parse_entity_lines(body, strlen(body), limit, out, cap);
    free(body);
    return written;
}

// True when `domain` is one the entities tool and the entity row accept. Re-exported so api.c has a
// single whitelist owner (entity.h), not a second copy that could drift.
bool cyd_ha_entity_domain_allowed(const char *domain) {
    return cyd_entity_domain_allowed(domain);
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
        if (row->type == CYD_ROW_ENTITY) {
            if (row->entity[0] == '\0') continue;
            polled++;
            char state[48];
            if (cyd_ha_get_state(row->entity, state, sizeof(state)) != ESP_OK) {
                // Keep the last good value; device_status.ha and the strip report the outage.
                continue;
            }
            int32_t value_m = row->value_m;
            if (cyd_entity_is_number(row)) {
                if (!cyd_entity_parse_number(state, &value_m)) value_m = row->value_m;
            } else {
                value_m = 0;
            }
            if (cyd_model_set_row_entity(row->id, state, value_m, cyd_entity_state_tone(state),
                                         strcmp(state, "on") == 0)) {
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

// Test-only: inject the bound-entity snapshot allocation failure that M8 maps to a structured 503.
// Declared extern by the tests; not in ha.h because it exists only in the host build.
void cyd_ha_test_fail_states_snapshot(bool fail) {
    s_test_fail_states_snapshot = fail;
}
void cyd_ha_test_fail_template_alloc(bool fail) {
    s_test_fail_template_alloc = fail;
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
    config_lock_take();
    snprintf(config.url, sizeof(config.url), "%s", s_base_url);
    config.configured = s_configured;
    config.has_token = s_token[0] != '\0';
    config_lock_give();
    return config;
}

cyd_ha_config_result_t cyd_ha_config_set(const char *url, const char *token) {
    cyd_ha_config_result_t result;
    memset(&result, 0, sizeof(result));
    const cyd_ha_config_t current = cyd_ha_config_get();

    if (url == NULL && token == NULL) {
        // Nothing to change: report the effective configuration.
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
    if (url != NULL && token == NULL && current.has_token && strcmp(url, current.url) != 0) {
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
    config_lock_init();
    config_lock_take();
    s_configured = load_config();
    s_up = false;
    snprintf(result.url, sizeof(result.url), "%s", s_base_url);
    result.has_token = s_token[0] != '\0';
    config_lock_give();

    result.ok = true;
    // A device that was unconfigured at boot starts polling now that it has credentials.
    poll_start_once();
    return result;
}
