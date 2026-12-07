#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Status LED on the RGB pins (active low). Init after the display, which owns LEDC timer 0.
typedef enum {
    CYD_STATUS_IDLE = 0,      // idle: green (WiFi+HA ok, no prompt)
    CYD_STATUS_CONNECTED,     // retained for the boot call site: green
    CYD_STATUS_ERROR,         // error / HA down: red
    CYD_STATUS_PROMPT,        // pending unanswered prompt: amber
    CYD_STATUS_AGENT,         // brief agent-call flash: blue
} cyd_status_t;

// Semantic LED state. Kept separate from cyd_status_t so the mapping can be host-tested without the
// LEDC driver.
typedef enum {
    CYD_LED_IDLE = 0,   // green
    CYD_LED_PROMPT,     // amber
    CYD_LED_ERROR,      // red
    CYD_LED_AGENT,      // blue (brief)
} cyd_led_semantic_t;

// Per-channel brightness (0..255). The driver inverts it because the LED is active low.
typedef struct {
    uint8_t r;
    uint8_t g;
    uint8_t b;
} cyd_rgb_t;

// Pure: the colour for a semantic state. Host-tested (tests/test_status_wifi.c).
static inline cyd_rgb_t cyd_status_rgb_for(cyd_led_semantic_t semantic) {
    switch (semantic) {
        case CYD_LED_PROMPT:
            return (cyd_rgb_t){.r = 40, .g = 20, .b = 0};  // amber
        case CYD_LED_ERROR:
            return (cyd_rgb_t){.r = 48, .g = 0, .b = 0};   // red
        case CYD_LED_AGENT:
            return (cyd_rgb_t){.r = 0, .g = 0, .b = 48};   // blue
        case CYD_LED_IDLE:
        default:
            return (cyd_rgb_t){.r = 0, .g = 28, .b = 0};   // green
    }
}

// Pure: resolve the LED from existing device state. Precedence, highest first:
//   1. error latched, HA configured-but-down, or WiFi reconnecting -> red
//   2. a pending unanswered prompt                                  -> amber
//   3. an agent-call flash is active                                -> blue
//   4. otherwise (idle, or deliberately offline with no credentials)-> green
// `ha_configured == false` is not an error: the device is useful without HA. Host-tested.
static inline cyd_led_semantic_t cyd_status_resolve(bool error, bool ha_configured, bool ha_ok,
                                                    bool prompt_pending, bool agent_flash,
                                                    bool wifi_connecting) {
    if (error || (ha_configured && !ha_ok) || wifi_connecting) {
        return CYD_LED_ERROR;
    }
    if (prompt_pending) {
        return CYD_LED_PROMPT;
    }
    if (agent_flash) {
        return CYD_LED_AGENT;
    }
    return CYD_LED_IDLE;
}

// --- bounded heap guard ------------------------------------------------------------------------
//
// Heavy paths (a screen_set rebuild, an HA request) need a bounded, contiguous allocation. When the
// firmware is below these floors it must refuse or degrade with a structured error instead of
// gambling on an allocation and panicking. The transport no longer holds a 16 KB response buffer
// (tools/list streams, a tools/call allocates only its 4 KB result, and a screen save reuses that
// buffer), so the floors sit above 4 KB rather than above 16 KB. That lets a screen write proceed on
// a fragmented heap that used to answer 503. Host-tested.

#define CYD_HEAP_GUARD_MIN_FREE_BYTES (12u * 1024u)  // free heap floor
#define CYD_HEAP_GUARD_MIN_BLOCK_BYTES (6u * 1024u)  // largest-free-block floor (> one 4 KB result)

typedef enum {
    CYD_HEAP_OK = 0,
    CYD_HEAP_LOW,       // degrade: refuse heavy work, keep the device alive
    CYD_HEAP_CRITICAL,  // refuse everything that allocates; log and shed load
} cyd_heap_level_t;

// Pure: classify live heap numbers. Host-tested. `OK` at or above both floors; `CRITICAL` below half
// of either floor; `LOW` in between.
static inline cyd_heap_level_t cyd_heap_level(size_t free_bytes, size_t block_bytes) {
    if (free_bytes < (CYD_HEAP_GUARD_MIN_FREE_BYTES / 2u) ||
        block_bytes < (CYD_HEAP_GUARD_MIN_BLOCK_BYTES / 2u)) {
        return CYD_HEAP_CRITICAL;
    }
    if (free_bytes < CYD_HEAP_GUARD_MIN_FREE_BYTES ||
        block_bytes < CYD_HEAP_GUARD_MIN_BLOCK_BYTES) {
        return CYD_HEAP_LOW;
    }
    return CYD_HEAP_OK;
}

// Pure: true when a heavy operation may proceed (not LOW, not CRITICAL). Host-tested.
static inline bool cyd_heap_guard_ok(size_t free_bytes, size_t block_bytes) {
    return cyd_heap_level(free_bytes, block_bytes) == CYD_HEAP_OK;
}

// cyd_status_init also restores the persisted backlight brightness (F7) and starts the LED refresh
// timer; call it after the display is up so the backlight channel exists.
void cyd_status_init(void);

// Immediate override for callers that already know the state. The periodic refresh recomputes the
// LED from live state, so this is only a hint for the boot path.
void cyd_status_set(cyd_status_t status);

// Recompute the LED from existing state (WiFi, HA, pending prompt, agent-call flash). Called by a
// periodic esp_timer callback created in init — a timer, not a new task, and it only reads state.
void cyd_status_refresh(void);

// Hooks: a request arrived / an operation failed, when the caller knows better than the poller.
void cyd_status_note_agent_call(void);
void cyd_status_note_error(void);
void cyd_status_clear_error(void);

// Live heap level for the guard. Rates/labels for callers:
//   CYD_HEAP_OK       proceed.
//   CYD_HEAP_LOW      degrade: skip heavy work (HA request, screen rebuild).
//   CYD_HEAP_CRITICAL shed load: refuse allocations.
cyd_heap_level_t cyd_heap_guard_level_now(void);

// Admit a heavy operation. Returns false unless the level is OK, and logs a rate-limited warning
// (at most once per 10 s) so a tight heap cannot flood the console. `operation` is a short label such
// as "screen_set" or "ha_request". Callers must turn `false` into a structured error (see
// cyd_heap_guard_error) instead of allocating.
bool cyd_heap_guard_admit(const char *operation);

// Structured, client-safe reason for a guard refusal.
const char *cyd_heap_guard_error(void);

// Persist/restore the backlight percent in NVS. `save` clamps; `load` returns 100 when unset.
void cyd_status_brightness_save(uint8_t percent);
uint8_t cyd_status_brightness_load(void);

// Pure helper (host-tested): clamp any value into the valid 0..100 backlight range.
static inline uint8_t cyd_status_clamp_percent(long percent) {
    if (percent < 0) return 0;
    if (percent > 100) return 100;
    return (uint8_t)percent;
}
