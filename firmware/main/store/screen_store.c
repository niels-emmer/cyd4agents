#include "screen_store.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_spiffs.h"

static const char *TAG = "store";
#define MOUNT_POINT "/spiffs"
#define SCREEN_FILE MOUNT_POINT "/screen.json"
#define SCREEN_MAX 4096

static bool s_ready;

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
    FILE *file = fopen(SCREEN_FILE, "w");
    if (file == NULL) {
        ESP_LOGW(TAG, "cannot open %s for writing", SCREEN_FILE);
        return ESP_FAIL;
    }
    const size_t written = fwrite(json, 1, len, file);
    fclose(file);
    if (written != len) {
        ESP_LOGW(TAG, "short write: %u of %u", (unsigned)written, (unsigned)len);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "screen cached (%u bytes)", (unsigned)len);
    return ESP_OK;
}

esp_err_t cyd_screen_store_load(char *out, size_t cap, size_t *len) {
    if (!s_ready) {
        return ESP_ERR_INVALID_STATE;
    }
    FILE *file = fopen(SCREEN_FILE, "r");
    if (file == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    const size_t read = fread(out, 1, cap, file);
    fclose(file);
    if (read == 0 || read >= cap) {
        ESP_LOGW(TAG, "cached screen is empty or too large");
        return ESP_ERR_INVALID_SIZE;
    }
    out[read] = '\0';
    *len = read;
    return ESP_OK;
}
