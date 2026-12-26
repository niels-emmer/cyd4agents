#include "screen_store.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_spiffs.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "screen_store_logic.h"

static const char *TAG = "store";
#define MOUNT_POINT "/spiffs"
#define SLOT0_FILE MOUNT_POINT "/screen.0"
#define SLOT1_FILE MOUNT_POINT "/screen.1"
#define LEGACY_FILE MOUNT_POINT "/screen.json"
#define NVS_NAMESPACE "cyd"
#define NVS_KEY_SLOT "screen_slot"
#define SCREEN_MAX 4096

// row_update bursts are coalesced: the latest document stays in a bounded RAM copy and a periodic
// tick writes it. One second bounds the loss window on a power cut to about a second while keeping
// a 5-per-second burst at one flash write instead of five.
#define COALESCE_PERIOD_US (1000 * 1000)

static bool s_ready;
// Committed slot, or -1 until a load/save resolves it. Guarded by s_lock.
static int s_active = -1;

// The latest accepted document (pending or already committed). It is the coalescing buffer and
// the comparison baseline for the next save: 4096 bytes, the same bound the validator enforces.
// Allocated on the first save; if the allocation fails every save falls back to a synchronous
// write, so coalescing is an optimisation, never a durability requirement.
static char *s_doc;
static size_t s_doc_len;
static bool s_have_doc;
static bool s_dirty;
static SemaphoreHandle_t s_lock;
static esp_timer_handle_t s_flush_timer;

static void store_lock(void) {
    if (s_lock != NULL) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void store_unlock(void) {
    if (s_lock != NULL) {
        xSemaphoreGive(s_lock);
    }
}

static esp_err_t store_write_doc(const char *json, size_t len);
static void store_flush_locked(void);
static void store_flush_timer_cb(void *arg);

static const char *slot_path(uint8_t slot) {
    return slot == 0 ? SLOT0_FILE : SLOT1_FILE;
}

static esp_err_t pointer_load(uint8_t *out) {
    nvs_handle_t handle;
    esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);
    if (result != ESP_OK) {
        return result;
    }
    result = nvs_get_u8(handle, NVS_KEY_SLOT, out);
    nvs_close(handle);
    return result;
}

static esp_err_t pointer_commit(uint8_t slot) {
    nvs_handle_t handle;
    esp_err_t result = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (result != ESP_OK) {
        return result;
    }
    result = nvs_set_u8(handle, NVS_KEY_SLOT, slot);
    if (result == ESP_OK) {
        result = nvs_commit(handle);
    }
    nvs_close(handle);
    return result;
}

// True when the slot exists and holds a non-empty document that fits `cap`.
static bool slot_probe(uint8_t slot, size_t cap) {
    FILE *file = fopen(slot_path(slot), "rb");
    if (file == NULL) {
        return false;
    }
    bool ok = false;
    if (fseek(file, 0, SEEK_END) == 0) {
        const long size = ftell(file);
        ok = cyd_screen_doc_valid(size > 0 ? (size_t)size : 0, cap);
    }
    fclose(file);
    return ok;
}

static esp_err_t slot_write(uint8_t slot, const char *json, size_t len) {
    const char *path = slot_path(slot);
    FILE *file = fopen(path, "wb");
    if (file == NULL) {
        ESP_LOGW(TAG, "cannot open %s for writing", path);
        return ESP_FAIL;
    }
    size_t written = fwrite(json, 1, len, file);
    if (written == len) {
        fflush(file);
        fsync(fileno(file));
    }
    fclose(file);
    if (written != len) {
        ESP_LOGW(TAG, "short write: %u of %u", (unsigned)written, (unsigned)len);
        remove(path);
        return ESP_FAIL;
    }
    return ESP_OK;
}

// Reads the slot back and compares it byte-for-byte with what we meant to store. Streams in small
// chunks so the store adds no extra 4 KB buffer to the tight DRAM budget.
static bool slot_verify(uint8_t slot, const char *json, size_t len) {
    FILE *file = fopen(slot_path(slot), "rb");
    if (file == NULL) {
        return false;
    }
    char chunk[128];
    size_t offset = 0;
    bool ok = true;
    while (offset < len) {
        size_t want = len - offset;
        if (want > sizeof(chunk)) {
            want = sizeof(chunk);
        }
        const size_t got = fread(chunk, 1, want, file);
        if (got != want || memcmp(chunk, json + offset, want) != 0) {
            ok = false;
            break;
        }
        offset += got;
    }
    if (ok && fgetc(file) != EOF) {
        ok = false; // the file holds more than we wrote
    }
    fclose(file);
    return ok;
}

static esp_err_t slot_read(uint8_t slot, char *out, size_t cap, size_t *len) {
    FILE *file = fopen(slot_path(slot), "rb");
    if (file == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    const size_t read = fread(out, 1, cap, file);
    const bool larger = read == cap && fgetc(file) != EOF;
    fclose(file);
    if (larger || !cyd_screen_doc_valid(read, cap)) {
        ESP_LOGW(TAG, "cached screen slot %u is empty or too large", (unsigned)slot);
        return ESP_ERR_INVALID_SIZE;
    }
    out[read] = '\0';
    *len = read;
    return ESP_OK;
}

// One-time move from the old single file to slot 0. The document bytes are unchanged (same JSON
// format); only the location and the NVS pointer change.
static esp_err_t legacy_migrate(char *out, size_t cap, size_t *len) {
    FILE *file = fopen(LEGACY_FILE, "rb");
    if (file == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    const size_t read = fread(out, 1, cap, file);
    const bool larger = read == cap && fgetc(file) != EOF;
    fclose(file);
    if (larger || !cyd_screen_doc_valid(read, cap)) {
        return ESP_ERR_INVALID_SIZE;
    }
    out[read] = '\0';
    *len = read;
    if (slot_write(0, out, read) == ESP_OK && slot_verify(0, out, read)) {
        pointer_commit(0);
        s_active = 0;
        remove(LEGACY_FILE);
        ESP_LOGI(TAG, "migrated legacy screen cache into slot 0");
    }
    return ESP_OK;
}

esp_err_t cyd_screen_store_init(void) {
    if (s_ready) {
        return ESP_OK;
    }
    const esp_vfs_spiffs_conf_t config = {
        .base_path = MOUNT_POINT,
        .partition_label = "storage",
        // 4: the two screen slots plus the event journal's compaction (old + temp) can be open at
        // once, and a screen flush can overlap an append on another task.
        .max_files = 4,
        .format_if_mount_failed = true,
    };
    esp_err_t result = esp_vfs_spiffs_register(&config);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(result));
        return result;
    }
    s_ready = true;

    // Saves and the periodic flush run on different tasks (HTTP worker and esp_timer), so published
    // state is guarded rather than relying on the old single-writer ordering. If the mutex cannot
    // be created, save falls back to synchronous writes with no coalescing.
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (s_lock == NULL) {
        ESP_LOGW(TAG, "no store mutex; screen persistence will not coalesce");
    }
    // The flush runs on the esp_timer task, never the LVGL task, and adds no task stack of its own.
    if (s_flush_timer == NULL) {
        const esp_timer_create_args_t args = {
            .callback = store_flush_timer_cb,
            .arg = NULL,
            .dispatch_method = ESP_TIMER_TASK,
            .name = "screen_flush",
        };
        if (esp_timer_create(&args, &s_flush_timer) == ESP_OK) {
            if (esp_timer_start_periodic(s_flush_timer, COALESCE_PERIOD_US) != ESP_OK) {
                esp_timer_delete(s_flush_timer);
                s_flush_timer = NULL;
            }
        }
        if (s_flush_timer == NULL) {
            // Without a running tick a deferred document could never reach flash, so save must fall
            // back to synchronous writes.
            ESP_LOGW(TAG, "no flush timer; screen persistence will not coalesce");
        }
    }
    // There is no dirty buffer at boot, but flushing keeps the invariant local to the store.
    store_lock();
    store_flush_locked();
    store_unlock();

    size_t total = 0;
    size_t used = 0;
    esp_spiffs_info("storage", &total, &used);
    ESP_LOGI(TAG, "SPIFFS %.1f KB used of %.1f KB", used / 1024.0, total / 1024.0);
    return ESP_OK;
}

bool cyd_screen_store_ready(void) {
    return s_ready;
}

// Writes one document through the two-slot protocol (I6). Caller holds s_lock (or has exclusive
// ordering before the HTTP server starts). The model lock is never taken here, so a flash write
// never runs while it is held.
static esp_err_t store_write_doc(const char *json, size_t len) {
    // Write the inactive slot; with no committed slot yet, start at slot 0.
    const uint8_t target =
        s_active < 0 ? 0 : cyd_screen_inactive_slot((uint8_t)s_active);
    esp_err_t result = slot_write(target, json, len);
    if (result != ESP_OK) {
        return result;
    }
    if (!slot_verify(target, json, len)) {
        ESP_LOGE(TAG, "read-back of slot %u did not match; keeping the previous slot",
                 (unsigned)target);
        remove(slot_path(target));
        return ESP_FAIL;
    }
    result = pointer_commit(target);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "cannot commit screen slot pointer: %s", esp_err_to_name(result));
        return result;
    }
    s_active = target;
    ESP_LOGI(TAG, "screen cached in slot %u (%u bytes)", (unsigned)target, (unsigned)len);
    return ESP_OK;
}

// Writes a pending coalesced document. A failed write stays dirty so the next tick retries.
static void store_flush_locked(void) {
    if (!s_dirty || s_doc == NULL) {
        return;
    }
    if (store_write_doc(s_doc, s_doc_len) == ESP_OK) {
        s_dirty = false;
    }
}

static void store_flush_timer_cb(void *arg) {
    (void)arg;
    if (s_lock == NULL) {
        return;
    }
    // Never block the timer task behind a save that is already writing; the next tick retries.
    if (xSemaphoreTake(s_lock, 0) != pdTRUE) {
        return;
    }
    store_flush_locked();
    xSemaphoreGive(s_lock);
}

esp_err_t cyd_screen_store_save(const char *json, size_t len) {
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!cyd_screen_doc_valid(len, SCREEN_MAX)) {
        ESP_LOGW(TAG, "refusing to cache a %u-byte screen", (unsigned)len);
        return ESP_ERR_INVALID_SIZE;
    }
    if (s_lock == NULL) {
        // No mutex means no safe shared coalescing buffer: write through, as before.
        return store_write_doc(json, len);
    }

    store_lock();
    if (s_doc == NULL) {
        s_doc = malloc(SCREEN_MAX);
        if (s_doc == NULL) {
            // Coalescing is only an optimisation; degrade to the old synchronous behaviour.
            store_unlock();
            return store_write_doc(json, len);
        }
    }

    const cyd_screen_doc_diff_t diff =
        s_have_doc ? cyd_screen_doc_compare(s_doc, s_doc_len, json, len)
                   : CYD_SCREEN_DOC_STRUCTURAL;
    const cyd_store_write_action_t action =
        cyd_screen_store_write_action(diff, s_have_doc, s_flush_timer != NULL);

    // The newest document is the baseline for the next comparison and the buffer a deferred flush
    // writes, so copy it before acting. A structural document supersedes any pending value change.
    memcpy(s_doc, json, len);
    s_doc[len] = '\0';
    s_doc_len = len;
    s_have_doc = true;

    esp_err_t result = ESP_OK;
    switch (action) {
        case CYD_STORE_WRITE_SKIP:
            // Only rev (or nothing) differs: the stored document is already current.
            break;
        case CYD_STORE_WRITE_DEFER:
            s_dirty = true;
            break;
        case CYD_STORE_WRITE_NOW:
        default:
            result = store_write_doc(s_doc, s_doc_len);
            s_dirty = (result != ESP_OK);
            break;
    }
    store_unlock();
    return result;
}

static esp_err_t store_load_locked(char *out, size_t cap, size_t *len) {
    uint8_t pointer = 0;
    const bool have_pointer = pointer_load(&pointer) == ESP_OK;
    const int chosen =
        cyd_screen_choose_slot(have_pointer, pointer, slot_probe(0, cap), slot_probe(1, cap));
    if (chosen < 0) {
        return legacy_migrate(out, cap, len);
    }
    esp_err_t result = slot_read((uint8_t)chosen, out, cap, len);
    if (result != ESP_OK) {
        // The chosen slot's probe passed but the read did not; try the other one before giving up.
        const int other = chosen ^ 1;
        result = slot_read((uint8_t)other, out, cap, len);
        if (result != ESP_OK) {
            return result;
        }
        s_active = other;
        pointer_commit((uint8_t)other);
        return ESP_OK;
    }
    s_active = chosen;
    if (!have_pointer || pointer != chosen) {
        pointer_commit((uint8_t)chosen); // normalize a missing or stale pointer
    }
    return ESP_OK;
}

esp_err_t cyd_screen_store_load(char *out, size_t cap, size_t *len) {
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    store_lock();
    // A deferred value write must reach a slot before a read can observe the cache, so boot restore
    // and any later load always see the latest accepted document.
    store_flush_locked();
    const esp_err_t result = store_load_locked(out, cap, len);
    store_unlock();
    return result;
}
