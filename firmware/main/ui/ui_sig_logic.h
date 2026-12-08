// Pure change-signature inputs for the dashboard and its status sheet (M3/M7).
//
// Header-only and LVGL-free so `tests/test_ui_logic.c` can prove what does and does not trigger a
// redraw without a display:
//
//   * the main screen's signature hashes only the strip/badge state (Wi-Fi, HA). The status sheet's
//     data (free heap, uptime, SSID, IP, hostname, HA URL) lives in the sheet, not on the main
//     screen; hashing it made the 2 s heartbeat take the model lock and copy the whole ~5.8 KB
//     `cyd_screen_t` even when nothing visible changed (M3).
//   * the open status sheet has its own rebuild signature over the fields that change its layout or
//     identity (network address, SSID, hostname, firmware, HA state/URL, prompt presence). Heap,
//     free-block, uptime and the model revision are refreshed in place by `ui.c`, so they do not
//     force a delete/recreate of the sheet (M7). `rev` in particular changes for row values the
//     sheet never shows.
//
// The mix is FNV-1a, the same one `compute_sig` uses, so the pieces compose.
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

static inline uint32_t cyd_ui_sig_mix(uint32_t hash, uint32_t value) {
    hash ^= value;
    hash *= 16777619u;
    return hash;
}

static inline uint32_t cyd_ui_sig_str(uint32_t hash, const char *text) {
    if (text == NULL) {
        return cyd_ui_sig_mix(hash, 0xffffffffu);
    }
    while (*text != '\0') {
        hash = cyd_ui_sig_mix(hash, (uint8_t)*text);
        text++;
    }
    return cyd_ui_sig_mix(hash, 0x9e3779b9u);
}

// Main-screen status contribution: only the strip/status-dot/badge state. Deliberately no heap,
// uptime, SSID, IP, hostname or HA URL.
static inline uint32_t cyd_ui_main_status_sig(uint32_t hash, bool wifi, bool ha) {
    hash = cyd_ui_sig_mix(hash, wifi ? 1u : 0u);
    hash = cyd_ui_sig_mix(hash, ha ? 1u : 0u);
    return hash;
}

typedef struct {
    bool wifi;
    bool ha;
    bool prompt_active;
    int prompt_id;
    const char *ssid;
    const char *ip;
    const char *hostname;
    const char *fw;
    const char *ha_url;
} cyd_ui_sheet_sig_t;

// Rebuild trigger for the open status sheet: fields whose value or presence changes the sheet's
// structure. Heap/free-block/uptime/rev are intentionally absent; they are label refreshes.
static inline uint32_t cyd_ui_sheet_rebuild_sig(const cyd_ui_sheet_sig_t *in) {
    uint32_t hash = 2166136261u;
    hash = cyd_ui_sig_mix(hash, in->wifi ? 1u : 0u);
    hash = cyd_ui_sig_mix(hash, in->ha ? 1u : 0u);
    hash = cyd_ui_sig_mix(hash, in->prompt_active ? 1u : 0u);
    hash = cyd_ui_sig_mix(hash, (uint32_t)in->prompt_id);
    hash = cyd_ui_sig_str(hash, in->ssid);
    hash = cyd_ui_sig_str(hash, in->ip);
    hash = cyd_ui_sig_str(hash, in->hostname);
    hash = cyd_ui_sig_str(hash, in->fw);
    hash = cyd_ui_sig_str(hash, in->ha_url);
    return hash != 0 ? hash : 1u;
}
