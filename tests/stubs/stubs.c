// Host implementations of the ESP-IDF/FreeRTOS calls the pure modules use. These are test doubles:
// a mutex is a pthread mutex, a binary semaphore is a counted condition variable, and the clock is
// a counter the test can advance. Nothing here ships to the device.
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <time.h>

#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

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
// No test drives HA I/O; ha.c still links against these symbols.

esp_http_client_handle_t esp_http_client_init(const esp_http_client_config_t *config) {
    (void)config;
    return NULL;
}

esp_err_t esp_http_client_set_header(esp_http_client_handle_t client, const char *key,
                                     const char *value) {
    (void)client;
    (void)key;
    (void)value;
    return ESP_OK;
}

esp_err_t esp_http_client_set_post_field(esp_http_client_handle_t client, const char *data,
                                         int len) {
    (void)client;
    (void)data;
    (void)len;
    return ESP_OK;
}

esp_err_t esp_http_client_perform(esp_http_client_handle_t client) {
    (void)client;
    return ESP_FAIL;
}

int esp_http_client_get_status_code(esp_http_client_handle_t client) {
    (void)client;
    return 0;
}

int esp_http_client_read_response(esp_http_client_handle_t client, char *buffer, int len) {
    (void)client;
    (void)buffer;
    (void)len;
    return 0;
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
#endif
