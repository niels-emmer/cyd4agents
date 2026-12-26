#include "httpd.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "api.h"
#include "app.h"
#include "args.h"
#include "board.h"
#include "capture.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "events.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "mcp.h"
#include "net/httpd_helpers.h"
#include "net/wifi.h"
#include "provision.h"
#include "status/status.h"

static const char *TAG = "httpd";
#define BODY_MAX 4096
// Transient per-request response buffer (malloc'd, freed when the response is sent). tools/list is
// streamed straight from the static TOOLS_JSON and an MCP tools/call is streamed through emit_escaped,
// so this only has to hold one REST tool result, whose producer is itself capped at 4 KB. It used to
// be 16 KB for the whole listing; at a fragmented ~7 KB largest free block that allocation failed,
// taking tools/list and REST screen_set down with it. 4 KB is the largest block any request now needs.
#define RESP_MAX 4096

static bool authorised(httpd_req_t *req) {
    char header[160];
    if (httpd_req_get_hdr_value_str(req, "Authorization", header, sizeof(header)) != ESP_OK) {
        return false;
    }
    char expected[80];
    snprintf(expected, sizeof(expected), "Bearer %s", cyd_token_get());
    // Constant-time compare (F5): a plain strcmp leaks where the first mismatch is through timing.
    return cyd_ct_equal(header, strlen(header), expected, strlen(expected));
}

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *body) {
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, body);
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *message) {
    char body[192];
    snprintf(body, sizeof(body), "{\"error\":\"%s\"}", message);
    return send_json(req, status, body);
}

static const char *status_for(cyd_api_result_t result) {
    switch (result) {
        case CYD_API_OK: return "200 OK";
        case CYD_API_BAD_REQUEST: return "400 Bad Request";
        case CYD_API_UNAVAILABLE: return "503 Service Unavailable";
        case CYD_API_INTERNAL:
        default: return "500 Internal Server Error";
    }
}

static char *read_body(httpd_req_t *req, size_t *out_len) {
    *out_len = 0;
    const int length = req->content_len;
    if (length < 0 || length > BODY_MAX) {
        return NULL;
    }
    char *buffer = malloc((size_t)length + 1);
    if (buffer == NULL) {
        return NULL;
    }
    size_t received = 0;
    while (received < (size_t)length) {
        const int chunk = httpd_req_recv(req, buffer + received, (size_t)length - received);
        if (chunk <= 0) {
            free(buffer);
            return NULL;
        }
        received += (size_t)chunk;
    }
    buffer[received] = '\0';
    *out_len = received;
    return buffer;
}

// Runs an API tool and sends its JSON result. `args` may be NULL (empty object).
static esp_err_t run_tool(httpd_req_t *req, const char *tool, const char *args, size_t len) {
    // Heap guard before the response allocation: a heavy tool is refused with a structured 503 here
    // rather than after the 16 KB transport buffer is already held (see status.h).
    if (cyd_tool_is_heavy(tool) && !cyd_heap_guard_admit(tool)) {
        return send_error(req, "503 Service Unavailable", cyd_heap_guard_error());
    }
    char *out = malloc(RESP_MAX);
    if (out == NULL) {
        return send_error(req, "500 Internal Server Error", "out of memory");
    }
    char err[160] = "";
    const cyd_api_result_t result = cyd_api_call(tool, args != NULL ? args : "{}",
                                                 args != NULL ? len : 2, out, RESP_MAX, err,
                                                 sizeof(err));
    esp_err_t sent;
    if (result == CYD_API_OK) {
        sent = send_json(req, "200 OK", out);
    } else {
        sent = send_error(req, status_for(result), err[0] != '\0' ? err : "request failed");
    }
    free(out);
    return sent;
}

// --- async tool execution for the blocking waits (F3) -----------------------------------------
//
// `ask` and `wait_for_answer` may park for up to 25 s. Running them on the esp_http_server worker
// would tie up one worker per waiter; enough concurrent asks exhaust the pool. Instead the handler
// clones the request with httpd_req_async_handler_begin(), hands the clone plus the parsed arguments
// to a short-lived task, and returns immediately. The worker is free before the wait starts.
//
// The task owns the clone: it runs the unchanged api.c tool, sends exactly one response (success or
// error), then always calls httpd_req_async_handler_complete() so the socket/aux is released even if
// the client disconnected and the send failed. The cloned request must not be used after complete.
typedef struct {
    httpd_req_t *req;
    const char *tool;
    char *args;
    size_t args_len;
} async_tool_t;

#define ASYNC_TOOL_STACK 6144
// The PPM capture calls lv_refr_now() to render a whole frame. LVGL's normal task uses 10 KB for
// exactly this; running it on the 6144-byte HTTP worker overflowed once a 5-row/stepper screen was
// captured (F15). The capture therefore gets its own, larger task, and the worker returns at once.
#define ASYNC_PPM_STACK 14336

// F-3: at most one blocking wait may be in flight. Each wait clones a request and parks a 6 KB task
// for up to 25 s; several at once approach the board's free heap, and the device has one pending
// prompt anyway. The gate is one atomic word so the claim cannot race between HTTP worker tasks.
// A second wait is refused with a structured 503 instead of allocating another task.
static volatile int s_wait_slot;
static const char *wait_busy_error(void) { return "another blocking wait is in progress"; }

// Runs one API tool and sends exactly one response. Shared by the sync path and both async tasks.
static void respond_tool(httpd_req_t *req, const char *tool, const char *args, size_t len) {
    if (cyd_tool_is_heavy(tool) && !cyd_heap_guard_admit(tool)) {
        send_error(req, "503 Service Unavailable", cyd_heap_guard_error());
        return;
    }
    char *out = malloc(RESP_MAX);
    char err[160] = "";
    if (out == NULL) {
        send_error(req, "500 Internal Server Error", "out of memory");
        return;
    }
    const cyd_api_result_t result =
        cyd_api_call(tool, args != NULL ? args : "{}", args != NULL ? len : 2, out, RESP_MAX, err,
                     sizeof(err));
    if (result == CYD_API_OK) {
        send_json(req, "200 OK", out);
    } else {
        send_error(req, status_for(result), err[0] != '\0' ? err : "request failed");
    }
    free(out);
}

static void async_tool_task(void *arg) {
    async_tool_t *job = (async_tool_t *)arg;
    respond_tool(job->req, job->tool, job->args, job->args_len);
    free(job->args);
    // Always complete, even when the send above failed because the client went away. Completing an
    // already-disconnected request is valid; skipping it would leak the handler/socket.
    httpd_req_async_handler_complete(job->req);
    cyd_wait_slot_release(&s_wait_slot);
    free(job);
    vTaskDelete(NULL);
}

// Takes ownership of `args` in every path. Always returns ESP_OK once the response is owned by the
// async task (or has been sent synchronously on a fallback), so the worker never sends a second
// body for the same request.
static esp_err_t run_tool_async(httpd_req_t *req, const char *tool, char *args, size_t len) {
    if (!cyd_wait_slot_take(&s_wait_slot)) {
        free(args);
        return send_error(req, "503 Service Unavailable", wait_busy_error());
    }
    httpd_req_t *copy = NULL;
    const esp_err_t begun = httpd_req_async_handler_begin(req, &copy);
    if (begun != ESP_OK) {
        // No clone exists, so the original request is still ours to answer.
        free(args);
        cyd_wait_slot_release(&s_wait_slot);
        return send_error(req, "500 Internal Server Error", "async handler unavailable");
    }
    async_tool_t *job = malloc(sizeof(*job));
    if (job == NULL) {
        send_error(copy, "500 Internal Server Error", "out of memory");
        httpd_req_async_handler_complete(copy);
        free(args);
        cyd_wait_slot_release(&s_wait_slot);
        return ESP_OK;
    }
    job->req = copy;
    job->tool = tool;
    job->args = args;
    job->args_len = len;
    if (xTaskCreate(async_tool_task, "http_tool", ASYNC_TOOL_STACK, job, tskIDLE_PRIORITY + 5, NULL) !=
        pdPASS) {
        // Could not spawn the task: answer on the clone ourselves so exactly one body goes out.
        send_error(copy, "500 Internal Server Error", "out of memory");
        httpd_req_async_handler_complete(copy);
        free(args);
        free(job);
        cyd_wait_slot_release(&s_wait_slot);
        return ESP_OK;
    }
    return ESP_OK;
}

// `POST /api/events/wait` is the REST mirror of polling: it parks until a new event arrives or the
// window expires. It gets the same async treatment as `ask` so a waiting script never occupies an
// HTTP worker for up to 25 s (F3/I10).
typedef struct {
    httpd_req_t *req;
    long after;
    long timeout;
} async_wait_t;

static void async_wait_task(void *arg) {
    async_wait_t *job = (async_wait_t *)arg;
    const TickType_t start = xTaskGetTickCount();
    while (cyd_events_next_seq() <= (uint32_t)job->after &&
           (xTaskGetTickCount() - start) < pdMS_TO_TICKS(job->timeout)) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    char args[64];
    snprintf(args, sizeof(args), "{\"afterSeq\":%ld}", job->after);
    respond_tool(job->req, "events_get", args, strlen(args));
    httpd_req_async_handler_complete(job->req);
    cyd_wait_slot_release(&s_wait_slot);
    free(job);
    vTaskDelete(NULL);
}

static esp_err_t events_wait_async(httpd_req_t *req, long after, long timeout) {
    if (!cyd_wait_slot_take(&s_wait_slot)) {
        return send_error(req, "503 Service Unavailable", wait_busy_error());
    }
    httpd_req_t *copy = NULL;
    if (httpd_req_async_handler_begin(req, &copy) != ESP_OK) {
        cyd_wait_slot_release(&s_wait_slot);
        return send_error(req, "500 Internal Server Error", "async handler unavailable");
    }
    async_wait_t *job = malloc(sizeof(*job));
    if (job == NULL) {
        send_error(copy, "500 Internal Server Error", "out of memory");
        httpd_req_async_handler_complete(copy);
        cyd_wait_slot_release(&s_wait_slot);
        return ESP_OK;
    }
    job->req = copy;
    job->after = after;
    job->timeout = timeout;
    if (xTaskCreate(async_wait_task, "http_wait", ASYNC_TOOL_STACK, job, tskIDLE_PRIORITY + 5, NULL) !=
        pdPASS) {
        send_error(copy, "500 Internal Server Error", "out of memory");
        httpd_req_async_handler_complete(copy);
        free(job);
        cyd_wait_slot_release(&s_wait_slot);
    }
    return ESP_OK;
}

static bool query_value(httpd_req_t *req, const char *key, char *out, size_t cap) {
    const char *query = strchr(req->uri, '?');
    if (query == NULL) {
        return false;
    }
    query++;
    const size_t key_len = strlen(key);
    while (*query != '\0') {
        if (strncmp(query, key, key_len) == 0 && query[key_len] == '=') {
            const char *value = query + key_len + 1;
            size_t n = 0;
            while (value[n] != '\0' && value[n] != '&' && n + 1 < cap) {
                out[n] = value[n];
                n++;
            }
            out[n] = '\0';
            return true;
        }
        const char *next = strchr(query, '&');
        if (next == NULL) break;
        query = next + 1;
    }
    return false;
}

// --- health ------------------------------------------------------------------------------------

static esp_err_t health_get(httpd_req_t *req) {
    // Public liveness only (D14/F-5): do not fingerprint unauthenticated hosts with the firmware
    // version, IP, heap or WiFi state. `ok` says the HTTP server is up; `uptime` proves it is the
    // same boot. All detailed telemetry is behind the bearer gate via device_status.
    char body[64];
    snprintf(body, sizeof(body), "{\"ok\":true,\"uptime\":%lu}",
             (unsigned long)(esp_timer_get_time() / 1000000));
    return send_json(req, "200 OK", body);
}

// --- MCP ---------------------------------------------------------------------------------------

static esp_err_t send_mcp_result(httpd_req_t *req, int status, const char *body) {
    if (status == 202) {
        httpd_resp_set_status(req, "202 Accepted");
        return httpd_resp_send(req, NULL, 0);
    }
    return send_json(req, status == 200 ? "200 OK" : "400 Bad Request", body);
}

// An MCP `tools/call` `ask` or `wait_for_answer` parks for up to 25 s. It used to be dispatched
// synchronously on mcp_post()'s worker, so while it waited every other route — /health,
// /debug/screen.ppm, /debug/click, a second call — was unreachable (F16 / PLAN G13). Those two tools
// now take the same route as the REST mirror: clone the request, copy the id and arguments out of the
// body, run the unchanged api.c tool on a short-lived task, and return the worker at once. All other
// methods and tools stay synchronous.
typedef struct {
    httpd_req_t *req;
    cyd_mcp_call_t call;
    char *args;
} async_mcp_t;

// Streams one response piece to the request. A failed chunk means the client may have gone away; the
// handler still completes the (possibly async) request cleanly, so the error is deliberately ignored.
static void http_emit(void *ctx, const char *data, size_t len) {
    httpd_req_t *req = (httpd_req_t *)ctx;
    if (req != NULL && len > 0) httpd_resp_send_chunk(req, data, (ssize_t)len);
}

static void async_mcp_task(void *arg) {
    async_mcp_t *job = (async_mcp_t *)arg;
    httpd_resp_set_status(job->req, "200 OK");
    httpd_resp_set_type(job->req, "application/json");
    cyd_mcp_tool_stream(&job->call, http_emit, job->req, NULL);
    httpd_resp_send_chunk(job->req, NULL, 0);
    free(job->args);
    // Always complete, even when the client disconnected and the send above failed: skipping it
    // would leak the handler/socket, and completing an already-closed request is valid.
    httpd_req_async_handler_complete(job->req);
    cyd_wait_slot_release(&s_wait_slot);
    free(job);
    vTaskDelete(NULL);
}

// Returns ESP_OK when the async task owns the response (or the clone was answered here). Returns
// ESP_FAIL only while the original request is still ours to answer, so mcp_post() can fall back to
// the synchronous dispatcher and behaviour is never worse.
static esp_err_t mcp_defer(httpd_req_t *req, const cyd_mcp_call_t *call) {
    if (!cyd_wait_slot_take(&s_wait_slot)) {
        // Answer on the original request (still ours) and report it handled, so mcp_post() does
        // not fall back to the synchronous path that would park the worker for 25 s anyway.
        send_error(req, "503 Service Unavailable", wait_busy_error());
        return ESP_OK;
    }
    async_mcp_t *job = malloc(sizeof(*job));
    if (job == NULL) {
        cyd_wait_slot_release(&s_wait_slot);
        return ESP_FAIL;
    }
    char *args = malloc(call->arguments_len + 1);
    if (args == NULL) {
        free(job);
        cyd_wait_slot_release(&s_wait_slot);
        return ESP_FAIL;
    }
    memcpy(args, call->arguments, call->arguments_len);
    args[call->arguments_len] = '\0';
    memcpy(job->call.id, call->id, strlen(call->id) + 1);
    memcpy(job->call.name, call->name, strlen(call->name) + 1);
    job->call.arguments = args;
    job->call.arguments_len = call->arguments_len;
    job->args = args;

    httpd_req_t *copy = NULL;
    if (httpd_req_async_handler_begin(req, &copy) != ESP_OK) {
        free(args);
        free(job);
        cyd_wait_slot_release(&s_wait_slot);
        return ESP_FAIL;
    }
    job->req = copy;
    if (xTaskCreate(async_mcp_task, "mcp_tool", ASYNC_TOOL_STACK, job, tskIDLE_PRIORITY + 5, NULL) !=
        pdPASS) {
        // The clone is already ours and the worker will not answer it, so answer here exactly once.
        send_error(copy, "500 Internal Server Error", "out of memory");
        httpd_req_async_handler_complete(copy);
        free(args);
        free(job);
        cyd_wait_slot_release(&s_wait_slot);
    }
    return ESP_OK;
}

static esp_err_t mcp_post(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) {
        return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    }
    // Gate a heavy tools/call up front, so the guard measures the heap the request starts with rather
    // than after the 4 KB tool-result buffer is already held (status.h).
    if (cyd_body_calls_heavy_tool(body) && !cyd_heap_guard_admit("mcp")) {
        free(body);
        return send_error(req, "503 Service Unavailable", cyd_heap_guard_error());
    }
    // Classify once: an `ask`/`wait_for_answer` tools/call is handed to its own task, every other
    // request stays on the synchronous path. If the clone cannot be taken, fall through so the call
    // is answered synchronously rather than failing.
    cyd_mcp_call_t deferred;
    if (cyd_mcp_deferred_call(body, len, &deferred) && mcp_defer(req, &deferred) == ESP_OK) {
        cyd_status_note_agent_call();
        free(body);
        return ESP_OK;
    }
    // tools/list: stream the static listing straight out of rodata. This reply is ~14.8 KB and used to
    // need a 16 KB transient allocation, which a fragmented heap cannot satisfy; now it allocates
    // nothing and chunked framing costs the same bytes on the wire.
    char list_id[64];
    if (cyd_mcp_is_tools_list(body, len, list_id, sizeof(list_id))) {
        char head[96];
        const int head_len =
            snprintf(head, sizeof(head), "{\"jsonrpc\":\"2.0\",\"id\":%s,\"result\":", list_id);
        httpd_resp_set_status(req, "200 OK");
        httpd_resp_set_type(req, "application/json");
        if (head_len > 0 && (size_t)head_len < sizeof(head)) {
            httpd_resp_send_chunk(req, head, head_len);
        }
        size_t tools_len = 0;
        const char *tools = cyd_mcp_tools_json(&tools_len);
        httpd_resp_send_chunk(req, tools, (ssize_t)tools_len);
        httpd_resp_send_chunk(req, "}", 1);
        httpd_resp_send_chunk(req, NULL, 0);
        free(body);
        return ESP_OK;
    }
    // Every other tools/call: stream the envelope and the escaped result, so the only allocation is
    // the 4 KB tool-result buffer inside mcp.c. The set_brightness mirror stays here because the REST
    // route persists in brightness_post; `ok` is the streamed call's success, not a buffer scan.
    cyd_mcp_call_t call;
    if (cyd_mcp_tool_call(body, len, &call)) {
        // The raw quoted-name pre-scan above can be evaded with a JSON escape (screen\u005fset only
        // looks like "screen_set" after decoding). Re-check the guard on the decoded name before a
        // heavy tool runs; a refusal keeps the same structured 503 the pre-scan produces.
        if (cyd_tool_is_heavy(call.name) && !cyd_heap_guard_admit(call.name)) {
            free(body);
            return send_error(req, "503 Service Unavailable", cyd_heap_guard_error());
        }
        long brightness = -1;
        const bool mirror_brightness = cyd_mcp_brightness_percent(body, len, &brightness);
        cyd_status_note_agent_call();
        httpd_resp_set_status(req, "200 OK");
        httpd_resp_set_type(req, "application/json");
        bool ok = false;
        cyd_mcp_tool_stream(&call, http_emit, req, &ok);
        httpd_resp_send_chunk(req, NULL, 0);
        if (mirror_brightness && ok) cyd_status_brightness_save((uint8_t)brightness);
        free(body);
        return ESP_OK;
    }
    // initialize, ping, notifications, unknown methods and malformed calls: small replies that fit a
    // stack buffer, so the fallback allocates nothing either.
    char out[1024];
    const int status = cyd_mcp_handle(body, len, out, sizeof(out));
    free(body);
    return send_mcp_result(req, status, out);
}

static esp_err_t mcp_get(httpd_req_t *req) {
    httpd_resp_set_status(req, "405 Method Not Allowed");
    httpd_resp_set_hdr(req, "Allow", "POST");
    return httpd_resp_sendstr(req, "");
}

// --- screen ------------------------------------------------------------------------------------

static esp_err_t screen_get(httpd_req_t *req) {
    return run_tool(req, "screen_get", NULL, 0);
}

static esp_err_t screen_post(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) {
        return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    }
    char *args = NULL;
    size_t args_len = 0;
    const char *screen = NULL;
    size_t screen_len = 0;
    esp_err_t sent;
    // Accept both the raw screen document and {"screen":{...}}.
    if (len >= 2 && body[0] == '{') {
        // A top-level "screen" member is detected by a cheap prefix scan via args_find.
        if (args_find(body, len, "screen", &screen, &screen_len)) {
            args = body;
            args_len = len;
        } else {
            args = malloc(len + 16);
            if (args != NULL) {
                args_len = (size_t)snprintf(args, len + 16, "{\"screen\":%s}", body);
            }
        }
    }
    if (args != NULL) {
        sent = run_tool(req, "screen_set", args, args_len);
        if (args != body) free(args);
    } else {
        sent = send_error(req, "400 Bad Request", "body must be a screen object");
    }
    free(body);
    return sent;
}

static esp_err_t screen_edit_post(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    esp_err_t sent = run_tool(req, "screen_edit", body, len);
    free(body);
    return sent;
}

static esp_err_t row_patch(httpd_req_t *req) {
    const char *prefix = "/api/screen/row/";
    const char *id = req->uri + strlen(prefix);
    char id_copy[CYD_ID_LEN];
    size_t id_len = 0;
    while (id[id_len] != '\0' && id[id_len] != '?' && id_len + 1 < sizeof(id_copy)) {
        id_copy[id_len] = id[id_len];
        id_len++;
    }
    id_copy[id_len] = '\0';
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) {
        return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    }
    char *args = malloc(len + strlen(id_copy) + 32);
    if (args == NULL) {
        free(body);
        return send_error(req, "500 Internal Server Error", "out of memory");
    }
    if (len >= 2 && body[0] == '{' && body[len - 1] == '}') {
        snprintf(args, len + strlen(id_copy) + 32, "{\"id\":\"%s\",%.*s", id_copy, (int)(len - 1), body + 1);
    } else {
        snprintf(args, len + strlen(id_copy) + 32, "{\"id\":\"%s\"}", id_copy);
    }
    esp_err_t sent = run_tool(req, "row_update", args, strlen(args));
    free(args);
    free(body);
    return sent;
}

// --- events ------------------------------------------------------------------------------------

// Strictly parses a non-negative decimal query value into `out`. `present` reports whether the key
// was given at all; returns false when it was given but is not a plain non-negative integer, so a
// raw query string is never interpolated into the tool arguments (which would allow key injection).
static bool query_nonneg_long(httpd_req_t *req, const char *key, long *out, bool *present) {
    char text[16] = "";
    *present = query_value(req, key, text, sizeof(text));
    if (!*present) {
        return true;
    }
    if (text[0] == '\0') {
        return false;
    }
    for (const char *p = text; *p != '\0'; p++) {
        if (*p < '0' || *p > '9') {
            return false;
        }
    }
    char *end = NULL;
    errno = 0;
    const long value = strtol(text, &end, 10);
    if (errno == ERANGE || end == text || *end != '\0' || value < 0) {
        return false;
    }
    *out = value;
    return true;
}

static esp_err_t events_get(httpd_req_t *req) {
    long after = 0;
    long since = 0;
    bool have_after = false;
    bool have_since = false;
    if (!query_nonneg_long(req, "after", &after, &have_after) ||
        !query_nonneg_long(req, "since", &since, &have_since)) {
        return send_error(req, "400 Bad Request", "after and since must be non-negative integers");
    }
    char args[80];
    if (have_since) {
        snprintf(args, sizeof(args), "{\"afterSeq\":%ld,\"since\":%ld}", after, since);
    } else {
        snprintf(args, sizeof(args), "{\"afterSeq\":%ld}", after);
    }
    return run_tool(req, "events_get", args, strlen(args));
}

static esp_err_t events_wait(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) {
        return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    }
    long after = (long)(cyd_events_next_seq() - 1);
    long timeout = 25000;
    args_int(body, len, "afterSeq", &after);
    args_int(body, len, "timeoutMs", &timeout);
    free(body);
    if (timeout <= 0 || timeout > 25000) timeout = 25000;
    // The wait runs on its own task so the HTTP worker is released immediately (F3).
    return events_wait_async(req, after, timeout);
}

// --- alerts / ask / presence -------------------------------------------------------------------

static esp_err_t alert_get(httpd_req_t *req) {
    char body[1024];
    cyd_alerts_to_json(body, sizeof(body));
    return send_json(req, "200 OK", body);
}

static esp_err_t alert_post(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    esp_err_t sent = run_tool(req, "alert", body, len);
    free(body);
    return sent;
}

static esp_err_t alert_delete(httpd_req_t *req) {
    const char *prefix = "/api/alert/";
    const long id = strtol(req->uri + strlen(prefix), NULL, 10);
    char args[48];
    snprintf(args, sizeof(args), "{\"id\":%ld}", id);
    return run_tool(req, "dismiss", args, strlen(args));
}

static esp_err_t ask_post(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    // The body is read here while the worker still owns the socket; the wait itself runs async.
    return run_tool_async(req, "ask", body, len);
}

static esp_err_t ask_sub(httpd_req_t *req) {
    const char *prefix = "/api/ask/";
    char *rest = (char *)(req->uri + strlen(prefix));
    const long id = strtol(rest, NULL, 10);
    const bool is_wait = strstr(rest, "/wait") != NULL;
    long timeout = 25000;
    if (is_wait && req->content_len > 0) {
        size_t len = 0;
        char *body = read_body(req, &len);
        if (body != NULL) {
                args_int(body, len, "timeoutMs", &timeout);
            free(body);
        }
    }
    if (timeout <= 0 || timeout > 25000) timeout = 25000;
    if (is_wait && req->method == HTTP_POST) {
        // wait_for_answer can block for up to 25 s, so it runs off the HTTP worker (F3).
        char *args = malloc(64);
        if (args == NULL) return send_error(req, "500 Internal Server Error", "out of memory");
        snprintf(args, 64, "{\"promptId\":%ld,\"timeoutMs\":%ld}", id, timeout);
        return run_tool_async(req, "wait_for_answer", args, strlen(args));
    }
    char args[64];
    snprintf(args, sizeof(args), "{\"promptId\":%ld}", id);
    return run_tool(req, "cancel_prompt", args, strlen(args));
}

static esp_err_t presence_post(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    esp_err_t sent = run_tool(req, "presence", body, len);
    free(body);
    return sent;
}

// --- Home Assistant ----------------------------------------------------------------------------

static esp_err_t ha_states_get(httpd_req_t *req) {
    char entity[64] = "";
    char domain[24] = "";
    query_value(req, "entity", entity, sizeof(entity));
    query_value(req, "domain", domain, sizeof(domain));
    char args[128];
    snprintf(args, sizeof(args), "{\"entity\":\"%s\",\"domain\":\"%s\"}", entity, domain);
    return run_tool(req, "ha_states", args, strlen(args));
}

static esp_err_t ha_call_post(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    esp_err_t sent = run_tool(req, "ha_call", body, len);
    free(body);
    return sent;
}

static esp_err_t scenes_get(httpd_req_t *req) {
    return run_tool(req, "ha_scenes", NULL, 0);
}

// REST mirror of ha_entities: ?domain=light&limit=8. `limit` is parsed as a number, not spliced into
// the arguments, so a non-numeric query cannot turn into invalid JSON.
static esp_err_t ha_entities_get(httpd_req_t *req) {
    char domain[24] = "";
    char limit_text[12] = "";
    query_value(req, "domain", domain, sizeof(domain));
    const bool has_limit = query_value(req, "limit", limit_text, sizeof(limit_text));
    char args[96];
    if (has_limit) {
        char *end = NULL;
        const long limit = strtol(limit_text, &end, 10);
        if (end != limit_text && *end == '\0') {
            snprintf(args, sizeof(args), "{\"domain\":\"%s\",\"limit\":%ld}", domain, limit);
            return run_tool(req, "ha_entities", args, strlen(args));
        }
    }
    snprintf(args, sizeof(args), "{\"domain\":\"%s\"}", domain);
    return run_tool(req, "ha_entities", args, strlen(args));
}

// REST mirror of display_config: GET reads the policy, POST applies the body (any subset).
static esp_err_t display_get(httpd_req_t *req) {
    return run_tool(req, "display_config", NULL, 0);
}

static esp_err_t display_post(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    esp_err_t sent = run_tool(req, "display_config", body, len);
    free(body);
    return sent;
}

static esp_err_t ha_config_get(httpd_req_t *req) {
    return run_tool(req, "ha_config_get", NULL, 0);
}

static esp_err_t ha_config_post(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    esp_err_t sent = run_tool(req, "ha_config_set", body, len);
    free(body);
    return sent;
}

// --- development capture -----------------------------------------------------------------------
//
// OFF in release images. CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS is default n in sdkconfig.defaults; a
// development build sets it to y (docs/DEVELOPMENT.md). /debug/click can impersonate a human tap,
// including answering the device's own ask, so it must never ship; /debug/screen.ppm exposes the
// whole framebuffer. When disabled, neither the handlers nor the routes exist in the image.
#if CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS

static httpd_req_t *s_capture_req;
static volatile bool s_ppm_busy;

static void ppm_chunk(const uint8_t *data, size_t len) {
    if (s_capture_req != NULL) {
        httpd_resp_send_chunk(s_capture_req, (const char *)data, len);
    }
}

typedef struct {
    httpd_req_t *req;
} ppm_job_t;

// Runs the whole-frame LVGL render and the PPM stream on a dedicated stack. See ASYNC_PPM_STACK.
static void ppm_task(void *arg) {
    ppm_job_t *job = (ppm_job_t *)arg;
    httpd_req_t *req = job->req;
    free(job);
    httpd_resp_set_status(req, "200 OK");
    httpd_resp_set_type(req, "image/x-portable-pixmap");
    char header[32];
    snprintf(header, sizeof(header), "P6\n%d %d\n255\n", BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    httpd_resp_send_chunk(req, header, (ssize_t)strlen(header));
    s_capture_req = req;
    cyd_capture_stream(ppm_chunk);
    s_capture_req = NULL;
    httpd_resp_send_chunk(req, NULL, 0);
    s_ppm_busy = false;
    httpd_req_async_handler_complete(req);
    vTaskDelete(NULL);
}

static esp_err_t screen_ppm(httpd_req_t *req) {
    // The PPM capture renders a whole frame and needs a working buffer; refuse it under the heap
    // guard rather than fail mid-stream after sending a 200 and a header.
    if (!cyd_heap_guard_admit("screen_ppm")) {
        return send_error(req, "503 Service Unavailable", cyd_heap_guard_error());
    }
    // One capture at a time: s_capture_req is a single slot, and a second concurrent stream would
    // interleave frames. The dev endpoint returns a clear 503 instead.
    if (s_ppm_busy) {
        return send_error(req, "503 Service Unavailable", "capture already in progress");
    }
    httpd_req_t *copy = NULL;
    if (httpd_req_async_handler_begin(req, &copy) != ESP_OK) {
        return send_error(req, "500 Internal Server Error", "async handler unavailable");
    }
    ppm_job_t *job = malloc(sizeof(*job));
    if (job == NULL) {
        send_error(copy, "500 Internal Server Error", "out of memory");
        httpd_req_async_handler_complete(copy);
        return ESP_OK;
    }
    job->req = copy;
    s_ppm_busy = true;
    if (xTaskCreate(ppm_task, "http_ppm", ASYNC_PPM_STACK, job, tskIDLE_PRIORITY + 5, NULL) != pdPASS) {
        s_ppm_busy = false;
        send_error(copy, "500 Internal Server Error", "out of memory");
        httpd_req_async_handler_complete(copy);
        free(job);
    }
    return ESP_OK;
}

#endif  // CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS

// --- system ------------------------------------------------------------------------------------

static esp_err_t device_get(httpd_req_t *req) {
    return run_tool(req, "device_status", NULL, 0);
}

#if CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS
// Development/test hook: behave as if the human tapped a row (executed on the LVGL task). Compiled
// out of release images with the rest of /debug/* (F-2).
static esp_err_t debug_click(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    char id[CYD_ID_LEN];
    const bool have_id = args_string(body, len, "id", id, sizeof(id));
    free(body);
    if (!have_id || !cyd_app_click_deferred(id)) {
        return send_error(req, "400 Bad Request", "id is required");
    }
    return send_json(req, "200 OK", "{\"ok\":true}");
}
#endif  // CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS

static esp_err_t brightness_post(httpd_req_t *req) {
    size_t len = 0;
    char *body = read_body(req, &len);
    if (body == NULL) return send_error(req, "400 Bad Request", "body must be 0..4096 bytes");
    // Parse the value only to mirror it into NVS; the api.c tool still validates and applies it.
    // A valid 0..100 integer is exactly what set_brightness accepts, so a successful parse here
    // means the applied value is the one we persist. cyd_status_init() restores it on the next boot.
    long percent = -1;
    const bool persist = args_int(body, len, "percent", &percent) && percent >= 0 && percent <= 100;
    esp_err_t sent = run_tool(req, "set_brightness", body, len);
    if (persist) {
        cyd_status_brightness_save((uint8_t)percent);
    }
    free(body);
    return sent;
}

static esp_err_t not_found(httpd_req_t *req) {
    return send_error(req, "404 Not Found", "no such route");
}

// --- public discovery (F6 superseded: these are intentional public routes) ----------------------
//
// `/health`, `/` and `/.well-known/mcp.json` are the three intentionally unauthenticated routes.
// None returns state, a credential or a route listing; they describe the device and its API so an
// agent or a human can discover it before it has a token.

static esp_err_t discovery_get(httpd_req_t *req) {
    char body[240];
    snprintf(body, sizeof(body),
             "{\"name\":\"cyd4agents\",\"mcp\":\"/mcp\",\"protocol\":\"2025-06-18\","
             "\"auth\":\"bearer\",\"health\":\"/health\",\"hostname\":\"%s\",\"tools\":%d}",
             CYD_WIFI_HOSTNAME, CYD_MCP_TOOL_COUNT);
    return send_json(req, "200 OK", body);
}

static esp_err_t landing_get(httpd_req_t *req) {
    static const char page[] =
        "<!doctype html><html><head><meta charset=\"utf-8\"><title>cyd4agents</title></head>"
        "<body style=\"font-family:system-ui,sans-serif;max-width:40rem;margin:3rem auto;padding:0 1rem\">"
        "<h1>cyd4agents</h1>"
        "<p>An ESP32 agent display and touch surface. It renders a declarative screen, answers "
        "agent questions with a tap, and controls Home Assistant on the LAN.</p>"
        "<h2>Endpoints</h2><ul>"
        "<li><code>POST /mcp</code> &mdash; MCP Streamable HTTP (JSON-RPC 2.0, Bearer token)</li>"
        "<li><code>/api/*</code> &mdash; REST mirror of the same tools</li>"
        "<li><a href=\"/health\">/health</a> &mdash; public liveness</li>"
        "<li><a href=\"/.well-known/mcp.json\">/.well-known/mcp.json</a> &mdash; public discovery</li>"
        "</ul><p>Send <code>Authorization: Bearer &lt;token&gt;</code> to every route except "
        "/health, / and this discovery document.</p></body></html>";
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_sendstr(req, page);
}

// Every /api and /mcp handler passes through here; /health is registered without the gate.
#define GATED(handler)                                                                             \
    static esp_err_t handler##_gated(httpd_req_t *req) {                                           \
        if (!authorised(req)) {                                                                    \
            return send_error(req, "401 Unauthorized", "missing or invalid bearer token");         \
        }                                                                                          \
        return handler(req);                                                                       \
    }

GATED(mcp_post)
GATED(screen_get)
GATED(screen_post)
GATED(screen_edit_post)
GATED(row_patch)
GATED(events_get)
GATED(events_wait)
GATED(alert_get)
GATED(alert_post)
GATED(alert_delete)
GATED(ask_post)
GATED(ask_sub)
GATED(presence_post)
GATED(ha_states_get)
GATED(ha_call_post)
GATED(scenes_get)
GATED(ha_entities_get)
GATED(ha_config_get)
GATED(ha_config_post)
GATED(display_get)
GATED(display_post)
GATED(device_get)
GATED(brightness_post)
#if CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS
GATED(screen_ppm)
GATED(debug_click)
#endif
// The catch-all is gated too (F6): every non-/health route passes the bearer gate. An
// unauthenticated unknown path therefore gets 401; an authenticated one gets 404. This is a
// normalised gated 404 rather than the old public alias/404 that exposed route existence.
GATED(not_found)

static const httpd_uri_t routes[] = {
    {.uri = "/health", .method = HTTP_GET, .handler = health_get},
    {.uri = "/", .method = HTTP_GET, .handler = landing_get},
    {.uri = "/.well-known/mcp.json", .method = HTTP_GET, .handler = discovery_get},
    {.uri = "/mcp", .method = HTTP_POST, .handler = mcp_post_gated},
    {.uri = "/mcp", .method = HTTP_GET, .handler = mcp_get},
    {.uri = "/api/screen", .method = HTTP_GET, .handler = screen_get_gated},
    {.uri = "/api/screen", .method = HTTP_POST, .handler = screen_post_gated},
    {.uri = "/api/screen/edit", .method = HTTP_POST, .handler = screen_edit_post_gated},
    {.uri = "/api/screen/row/*", .method = HTTP_PATCH, .handler = row_patch_gated},
    {.uri = "/api/events", .method = HTTP_GET, .handler = events_get_gated},
    {.uri = "/api/events/wait", .method = HTTP_POST, .handler = events_wait_gated},
    {.uri = "/api/alert", .method = HTTP_GET, .handler = alert_get_gated},
    {.uri = "/api/alert", .method = HTTP_POST, .handler = alert_post_gated},
    {.uri = "/api/alert/*", .method = HTTP_DELETE, .handler = alert_delete_gated},
    {.uri = "/api/ask", .method = HTTP_POST, .handler = ask_post_gated},
    {.uri = "/api/ask/*", .method = HTTP_POST, .handler = ask_sub_gated},
    {.uri = "/api/ask/*", .method = HTTP_DELETE, .handler = ask_sub_gated},
    {.uri = "/api/presence", .method = HTTP_POST, .handler = presence_post_gated},
    {.uri = "/api/ha/states", .method = HTTP_GET, .handler = ha_states_get_gated},
    {.uri = "/api/ha/call", .method = HTTP_POST, .handler = ha_call_post_gated},
    {.uri = "/api/display", .method = HTTP_GET, .handler = display_get_gated},
    {.uri = "/api/display", .method = HTTP_POST, .handler = display_post_gated},
    {.uri = "/api/ha/config", .method = HTTP_GET, .handler = ha_config_get_gated},
    {.uri = "/api/ha/config", .method = HTTP_POST, .handler = ha_config_post_gated},
    {.uri = "/api/scenes", .method = HTTP_GET, .handler = scenes_get_gated},
    {.uri = "/api/ha/entities", .method = HTTP_GET, .handler = ha_entities_get_gated},
    {.uri = "/api/device", .method = HTTP_GET, .handler = device_get_gated},
    {.uri = "/api/brightness", .method = HTTP_POST, .handler = brightness_post_gated},
#if CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS
    {.uri = "/debug/screen.ppm", .method = HTTP_GET, .handler = screen_ppm_gated},
    {.uri = "/debug/click", .method = HTTP_POST, .handler = debug_click_gated},
#endif
    {.uri = "/*", .method = HTTP_ANY, .handler = not_found_gated},
};

esp_err_t cyd_httpd_start(void) {
    // A listening socket needs lwIP. Refusing here is the difference between a logged error and the
    // assert-then-reboot loop an uninitialised stack produced (F17).
    if (!cyd_boot_net_ok(cyd_net_ready(), true)) {
        ESP_LOGE(TAG, "refusing to start HTTP: tcp/ip stack not initialised");
        return ESP_ERR_INVALID_STATE;
    }
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    // 40: release registers ~30 routes and a development build adds /debug/*; a little headroom
    // means a new route cannot silently fail registration at the limit.
    config.max_uri_handlers = 40;
    config.stack_size = 6144;
    config.lru_purge_enable = true;
    config.uri_match_fn = httpd_uri_match_wildcard;

    httpd_handle_t server = NULL;
    const esp_err_t result = httpd_start(&server, &config);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(result));
        return result;
    }
    for (size_t i = 0; i < sizeof(routes) / sizeof(routes[0]); i++) {
        const esp_err_t registered = httpd_register_uri_handler(server, &routes[i]);
        if (registered != ESP_OK) {
            ESP_LOGE(TAG, "route %s registration failed: %s", routes[i].uri,
                     esp_err_to_name(registered));
        }
    }
    ESP_LOGI(TAG, "HTTP + MCP listening on :80 (%u routes)", (unsigned)(sizeof(routes) / sizeof(routes[0])));
    return ESP_OK;
}
