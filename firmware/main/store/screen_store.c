#include "screen_store.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_spiffs.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "store";
#define MOUNT_POINT "/spiffs"
#define SLOT0_FILE MOUNT_POINT "/screen.0"
#define SLOT1_FILE MOUNT_POINT "/screen.1"
#define LEGACY_FILE MOUNT_POINT "/screen.json"
#define NVS_NAMESPACE "cyd"
#define NVS_KEY_SLOT "screen_slot"
#define SCREEN_MAX 4096

static bool s_ready;
// Committed slot, or -1 until a load/save resolves it. Guarded by the callers' single-writer
// ordering (init -> load before the HTTP server starts, then serialized saves).
static int s_active = -1;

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
        .max_files = 2,
        .format_if_mount_failed = true,
    };
    esp_err_t result = esp_vfs_spiffs_register(&config);
    if (result != ESP_OK) {
        ESP_LOGE(TAG, "SPIFFS mount failed: %s", esp_err_to_name(result));
        return result;
    }
    s_ready = true;
    size_t total = 0;
    size_t used = 0;
    esp_spiffs_info("storage", &total, &used);
    ESP_LOGI(TAG, "SPIFFS %.1f KB used of %.1f KB", used / 1024.0, total / 1024.0);
    return ESP_OK;
}

bool cyd_screen_store_ready(void) {
    return s_ready;
}

esp_err_t cyd_screen_store_save(const char *json, size_t len) {
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    if (!cyd_screen_doc_valid(len, SCREEN_MAX)) {
        ESP_LOGW(TAG, "refusing to cache a %u-byte screen", (unsigned)len);
        return ESP_ERR_INVALID_SIZE;
    }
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

esp_err_t cyd_screen_store_load(char *out, size_t cap, size_t *len) {
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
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
