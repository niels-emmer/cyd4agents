#pragma once

#include <stdbool.h>

#include "esp_err.h"

// Mounts SPIFFS on the storage partition. Safe to call more than once.
esp_err_t cyd_screen_store_init(void);

// Persists the current screen document (JSON) to SPIFFS.
esp_err_t cyd_screen_store_save(const char *json, size_t len);

// Reads the cached screen document. Returns ESP_ERR_NOT_FOUND when the device has never been sent
// one. The caller parses it (so validation and rendering share one path).
esp_err_t cyd_screen_store_load(char *out, size_t cap, size_t *len);

bool cyd_screen_store_ready(void);
