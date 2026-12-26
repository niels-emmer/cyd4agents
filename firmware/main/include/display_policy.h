// The persisted display policy: quiet hours and a day/night theme schedule applied from the
// heartbeat. Config lives in NVS (namespace `cyd`); the pure rules are in display_policy_logic.h.
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "display_policy_logic.h"

// The current policy (loaded from NVS once; defaults when unset).
cyd_display_policy_t cyd_display_policy_get(void);

// Validates the bounds and persists the policy to NVS. Returns false with a client-safe reason in
// `err` when a field is out of range or NVS cannot be written.
bool cyd_display_policy_set(const cyd_display_policy_t *policy, char *err, size_t err_cap);

// Applies the policy: sets the backlight (quiet brightness in the window, a pending prompt
// overrides it) and the renderer's theme override (day/night when the clock is synced). Called from
// the 2 s heartbeat; only writes the backlight/UI state when the result changes.
void cyd_display_policy_apply(void);

// Records the user's chosen brightness (from set_brightness) so the policy restores the new value
// outside quiet hours without an NVS read every tick.
void cyd_display_policy_note_brightness(uint8_t percent);
