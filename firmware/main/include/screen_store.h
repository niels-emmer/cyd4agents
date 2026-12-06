#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

// Two-slot screen cache (mirrors cyd-macropad D12).
//
// The parsed screen is persisted as the same JSON document as before, but into one of two SPIFFS
// files (`/spiffs/screen.0`, `/spiffs/screen.1`). A single NVS u8 (`cyd/screen_slot`) names the
// committed slot. Save writes the *inactive* slot, reads it back and compares, then commits the
// pointer; a power cut therefore costs at most the new document, never both. The old single-slot
// `/spiffs/screen.json` is still read once on boot and migrated into slot 0 (the bytes are the same
// JSON format, so only the location and pointer change).
//
// The selection/validation decisions below are pure and live in this header so the host tests can
// exercise them without SPIFFS, NVS or ESP-IDF.

#define CYD_SCREEN_SLOT_COUNT 2

// Mounts SPIFFS on the storage partition. Safe to call more than once.
esp_err_t cyd_screen_store_init(void);

// Persists the current screen document (JSON) to SPIFFS.
esp_err_t cyd_screen_store_save(const char *json, size_t len);

// Reads the cached screen document. Returns ESP_ERR_NOT_FOUND when the device has never been sent
// one. The caller parses it (so validation and rendering share one path).
esp_err_t cyd_screen_store_load(char *out, size_t cap, size_t *len);

bool cyd_screen_store_ready(void);

// A cached document is usable only when it is non-empty and strictly smaller than the caller's
// buffer (leaving room for the terminating NUL).
static inline bool cyd_screen_doc_valid(size_t len, size_t cap) {
    return len > 0 && len < cap;
}

// The slot to write next: always the one that is not current.
static inline uint8_t cyd_screen_inactive_slot(uint8_t active) {
    return (uint8_t)(active ^ 1u);
}

// Which slot to load at boot. Prefer the committed slot when it is readable; otherwise fall back to
// either readable slot (so a torn pointer or half-finished save never hides a good copy). Returns a
// slot index, or -1 when neither slot holds a usable document.
static inline int cyd_screen_choose_slot(bool have_commit, uint8_t commit, bool slot0_ok,
                                         bool slot1_ok) {
    if (have_commit && commit < CYD_SCREEN_SLOT_COUNT) {
        if (commit == 0 && slot0_ok) {
            return 0;
        }
        if (commit == 1 && slot1_ok) {
            return 1;
        }
    }
    if (slot0_ok) {
        return 0;
    }
    if (slot1_ok) {
        return 1;
    }
    return -1;
}
