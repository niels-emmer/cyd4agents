// Host implementations of the ESP-IDF/FreeRTOS calls the pure modules use. These are test doubles:
// a mutex is a pthread mutex, a binary semaphore is a counted condition variable, and the clock is
// a counter the test can advance. Nothing here ships to the device.
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "clock.h"
#include "clock_stub.h"
#include "esp_http_client.h"
#include "nvs.h"
#include "ui.h"

// --- clock ------------------------------------------------------------------------------------

static int64_t g_now_us;

int64_t esp_timer_get_time(void) {
    return g_now_us;
}

void stub_advance_us(int64_t delta_us) {
    g_now_us += delta_us;
}

void stub_reset_clock(void) {
    g_now_us = 0;
}

// --- wall clock -------------------------------------------------------------------------------
// Host tests drive the epoch directly; 0 means the device clock is not synchronised yet.

static uint32_t g_epoch;

void stub_set_epoch(uint32_t epoch) {
    g_epoch = epoch;
}

uint32_t stub_get_epoch(void) {
    return g_epoch;
}

uint32_t cyd_clock_epoch(void) {
    return g_epoch >= CYD_CLOCK_MIN_EPOCH ? g_epoch : 0;
}

bool cyd_clock_synced(void) {
    return cyd_clock_epoch() != 0;
}

esp_err_t cyd_clock_start(void) {
    return ESP_OK;
}

// --- semaphores -------------------------------------------------------------------------------

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t changed;
    int count;
    int binary;
} stub_sem_t;

static SemaphoreHandle_t make_sem(int initial, int binary) {
    stub_sem_t *sem = (stub_sem_t *)calloc(1, sizeof(*sem));
    if (sem == NULL) {
        return NULL;
    }
    pthread_mutex_init(&sem->lock, NULL);
    pthread_cond_init(&sem->changed, NULL);
    sem->count = initial;
    sem->binary = binary;
    return (SemaphoreHandle_t)sem;
}

SemaphoreHandle_t xSemaphoreCreateMutex(void) {
    // A mutex is available on creation.
    return make_sem(1, 0);
}

SemaphoreHandle_t xSemaphoreCreateBinary(void) {
    return make_sem(0, 1);
}

BaseType_t xSemaphoreTake(SemaphoreHandle_t handle, TickType_t ticks_to_wait) {
    stub_sem_t *sem = (stub_sem_t *)handle;
    if (sem == NULL) {
        return pdFALSE;
    }
    pthread_mutex_lock(&sem->lock);
    if (ticks_to_wait == 0) {
        if (sem->count > 0) {
            sem->count--;
            pthread_mutex_unlock(&sem->lock);
            return pdTRUE;
        }
        pthread_mutex_unlock(&sem->lock);
        return pdFALSE;
    }
    if (ticks_to_wait != portMAX_DELAY) {
        struct timespec deadline;
        clock_gettime(CLOCK_REALTIME, &deadline);
        const long ms = (long)ticks_to_wait;
        deadline.tv_sec += ms / 1000;
        deadline.tv_nsec += (ms % 1000) * 1000000L;
        if (deadline.tv_nsec >= 1000000000L) {
            deadline.tv_sec += 1;
            deadline.tv_nsec -= 1000000000L;
        }
        while (sem->count == 0) {
            if (pthread_cond_timedwait(&sem->changed, &sem->lock, &deadline) == ETIMEDOUT) {
                pthread_mutex_unlock(&sem->lock);
                return sem->count > 0 ? (sem->count--, pdTRUE) : pdFALSE;
            }
        }
    } else {
        while (sem->count == 0) {
            pthread_cond_wait(&sem->changed, &sem->lock);
        }
    }
    sem->count--;
    pthread_mutex_unlock(&sem->lock);
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t handle) {
    stub_sem_t *sem = (stub_sem_t *)handle;
    if (sem == NULL) {
        return pdFALSE;
    }
    pthread_mutex_lock(&sem->lock);
    if (sem->binary) {
        sem->count = 1;
    } else {
        sem->count++;
    }
    pthread_cond_signal(&sem->changed);
    pthread_mutex_unlock(&sem->lock);
    return pdTRUE;
}

// --- tasks ------------------------------------------------------------------------------------

BaseType_t xTaskCreate(void (*task)(void *), const char *name, uint32_t stack_depth, void *arg,
                       UBaseType_t priority, TaskHandle_t *out_handle) {
    // The tests never start the housekeeping task; accept and ignore it.
    (void)task;
    (void)name;
    (void)stack_depth;
    (void)arg;
    (void)priority;
    if (out_handle != NULL) {
        *out_handle = NULL;
    }
    return pdTRUE;
}

void vTaskDelay(TickType_t ticks) {
    (void)ticks;
}

// --- HTTP client ------------------------------------------------------------------------------
// A programmable double: tests record what ha.c built (URL, Authorization header, POST body) and
// choose the perform result, status code and response body. This lets test_ha.c exercise the URL/
// header construction and every error path without a network.

typedef struct {
    int unused;
} stub_http_client_t;

static stub_http_client_t g_http_client;
static char g_http_url[256];
static char g_http_auth[512];
static char g_http_post[1024];
static char g_http_body[4096];
static int g_http_status = 200;
static esp_err_t g_http_perform = ESP_OK;
static int g_http_init_fails;
static int g_http_calls;
static http_event_handle_cb g_http_handler;
static void *g_http_user;

void stub_http_reset(void) {
    g_http_url[0] = '\0';
    g_http_auth[0] = '\0';
    g_http_post[0] = '\0';
    g_http_body[0] = '\0';
    g_http_status = 200;
    g_http_perform = ESP_OK;
    g_http_init_fails = 0;
    g_http_calls = 0;
}

void stub_http_set_response(const char *body, int status, esp_err_t perform_result) {
    snprintf(g_http_body, sizeof(g_http_body), "%s", body != NULL ? body : "");
    g_http_status = status;
    g_http_perform = perform_result;
}

void stub_http_fail_init(void) {
    g_http_init_fails = 1;
}

const char *stub_http_url(void) { return g_http_url; }
const char *stub_http_auth(void) { return g_http_auth; }
const char *stub_http_post(void) { return g_http_post; }
int stub_http_call_count(void) { return g_http_calls; }

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config) {
    if (g_http_init_fails) {
        return NULL;
    }
    g_http_url[0] = '\0';
    if (config != NULL && config->url != NULL) {
        snprintf(g_http_url, sizeof(g_http_url), "%s", config->url);
    }
    g_http_handler = config != NULL ? config->event_handler : NULL;
    g_http_user = config != NULL ? config->user_data : NULL;
    return (esp_http_client_handle_t)&g_http_client;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *key,
                                     const char *value) {
    (void)client;
    if (key != NULL && value != NULL && strcmp(key, "Authorization") == 0) {
        snprintf(g_http_auth, sizeof(g_http_auth), "%s", value);
    }
    return ESP_OK;
}

esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char *data,
                                         int len) {
    (void)client;
    if (data != NULL && len > 0) {
        size_t n = (size_t)len;
        if (n >= sizeof(g_http_post)) {
            n = sizeof(g_http_post) - 1;
        }
        memcpy(g_http_post, data, n);
        g_http_post[n] = '\0';
    }
    return ESP_OK;
}

esp_err_t esp_http_client_perform(esp_http_client_handle_t client) {
    (void)client;
    g_http_calls++;
    // Mirror IDF: the body is delivered to the application event handler, not retained.
    if (g_http_perform == ESP_OK && g_http_handler != NULL) {
        esp_http_client_event_t evt = {
            .event_id = HTTP_EVENT_ON_DATA,
            .data = g_http_body,
            .data_len = (int)strlen(g_http_body),
            .user_data = g_http_user,
        };
        g_http_handler(&evt);
    }
    return g_http_perform;
}

int esp_http_client_get_status_code(esp_http_client_handle_t client) {
    (void)client;
    return g_http_status;
}

int esp_http_client_read_response(esp_http_client_handle_t client, char *buffer, int len) {
    (void)client;
    if (buffer == NULL || len <= 0) {
        return 0;
    }
    size_t n = strlen(g_http_body);
    if (n > (size_t)(len - 1)) {
        n = (size_t)(len - 1);
    }
    memcpy(buffer, g_http_body, n);
    buffer[n] = '\0';
    return (int)n;
}

void esp_http_client_cleanup(esp_http_client_handle_t client) {
    (void)client;
}

// --- NVS --------------------------------------------------------------------------------------
// No stored configuration: s_configured stays false in the host build.

esp_err_t nvs_open(const char *name, nvs_open_mode_t open_mode, nvs_handle_t *out_handle) {
    (void)name;
    (void)open_mode;
    if (out_handle != NULL) {
        *out_handle = 0;
    }
    return ESP_FAIL;
}

esp_err_t nvs_get_str(nvs_handle_t handle, const char *key, char *out_value, size_t *length) {
    (void)handle;
    (void)key;
    (void)out_value;
    (void)length;
    return ESP_FAIL;
}

esp_err_t nvs_set_str(nvs_handle_t handle, const char *key, const char *value) {
    (void)handle;
    (void)key;
    (void)value;
    return ESP_FAIL;
}

esp_err_t nvs_commit(nvs_handle_t handle) {
    (void)handle;
    return ESP_FAIL;
}

void nvs_close(nvs_handle_t handle) {
    (void)handle;
}

// --- UI ---------------------------------------------------------------------------------------
// ha.c calls cyd_ui_sync() after a poll changes the model; the poller is not driven in host tests.
// The simulator links the real ui/ui.c instead, so it defines CYD_SIM_HAS_UI to omit this double.

#ifndef CYD_SIM_HAS_UI
void cyd_ui_sync(bool already_locked) {
    (void)already_locked;
}

// ha.c's async tap worker maps a transport failure to a deferred toast; record it so tests can
// assert the failure mapping without an LVGL task.
static char g_ui_toast[64];

void cyd_ui_toast_async(const char *text, cyd_tone_t tone) {
    (void)tone;
    snprintf(g_ui_toast, sizeof(g_ui_toast), "%s", text != NULL ? text : "");
}

const char *stub_ui_last_toast(void) {
    return g_ui_toast;
}

void stub_ui_reset_toast(void) {
    g_ui_toast[0] = '\0';
}
#endif
