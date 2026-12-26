#include "display_policy.h"

#include <string.h>

#include "clock.h"
#include "display/display.h"
#include "esp_err.h"
#include "esp_log.h"
#include "events.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "status/status.h"
#include "ui.h"

static const char *TAG = "policy";

// Same NVS namespace as the rest of the device config (wifi.c/status.c); keys are <= 15 chars.
#define NVS_NAMESPACE "cyd"
#define KEY_TZ "tz_min"
#define KEY_QUIET "dq_on"
#define KEY_QFROM "dq_from"
#define KEY_QTO "dq_to"
#define KEY_QBRI "dq_bri"
#define KEY_TSCHED "th_sched"
#define KEY_DAY "th_day"
#define KEY_NIGHT "th_night"

// Shared state is touched from the heartbeat task (apply) and the HTTP worker (get/set from
// display_config, note_brightness from set_brightness), so one mutex guards it.
static SemaphoreHandle_t s_lock;
static cyd_display_policy_t s_policy;
static bool s_loaded;

// Cached user brightness (NVS load once, updated by set_brightness) and what was last written to
// the PWM channel, so a steady tick is a no-op.
static uint8_t s_user_brightness;
static bool s_user_valid;
static uint8_t s_output_brightness;
static bool s_output_valid;

// Set when an explicit set_brightness arrives inside a quiet window: the panel stays at the user
// brightness for the rest of that window instead of being dimmed back within 2 s.
static bool s_last_quiet;
static bool s_awake_override;

// What the renderer was last told about the theme override.
static bool s_override_valid;
static bool s_override_active;
static cyd_theme_t s_override_theme;

static void policy_lock(void) {
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }
    if (s_lock != NULL) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

static void policy_unlock(void) {
    if (s_lock != NULL) {
        xSemaphoreGive(s_lock);
    }
}

// Caller holds the lock.
static void policy_load_locked(void) {
    cyd_display_policy_t p = cyd_policy_default();
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) == ESP_OK) {
        int32_t tz = 0;
        uint16_t from = 0;
        uint16_t to = 0;
        uint8_t quiet = 0;
        uint8_t brightness = 0;
        uint8_t schedule = 0;
        uint8_t day = 0;
        uint8_t night = 0;
        if (nvs_get_i32(handle, KEY_TZ, &tz) == ESP_OK && tz >= CYD_POLICY_TZ_MIN &&
            tz <= CYD_POLICY_TZ_MAX) {
            p.tz_offset_min = (int16_t)tz;
        }
        if (nvs_get_u16(handle, KEY_QFROM, &from) == ESP_OK && from < CYD_POLICY_DAY_MINUTES) {
            p.quiet_from_min = from;
        }
        if (nvs_get_u16(handle, KEY_QTO, &to) == ESP_OK && to < CYD_POLICY_DAY_MINUTES) {
            p.quiet_to_min = to;
        }
        if (nvs_get_u8(handle, KEY_QBRI, &brightness) == ESP_OK && brightness <= 100) {
            p.quiet_brightness = brightness;
        }
        if (nvs_get_u8(handle, KEY_QUIET, &quiet) == ESP_OK) {
            p.quiet_enabled = quiet != 0;
        }
        if (nvs_get_u8(handle, KEY_TSCHED, &schedule) == ESP_OK) {
            p.theme_schedule = schedule != 0;
        }
        if (nvs_get_u8(handle, KEY_DAY, &day) == ESP_OK && day <= (uint8_t)CYD_THEME_CONTRAST) {
            p.day_theme = (cyd_theme_t)day;
        }
        if (nvs_get_u8(handle, KEY_NIGHT, &night) == ESP_OK &&
            night <= (uint8_t)CYD_THEME_CONTRAST) {
            p.night_theme = (cyd_theme_t)night;
        }
        nvs_close(handle);
    }
    // An empty window (from == to) is something the API refuses to store; treat it as disabled so
    // the loaded state is always one the API could have produced.
    if (p.quiet_from_min == p.quiet_to_min) {
        p.quiet_enabled = false;
    }
    s_policy = p;
    s_loaded = true;
    // The renderer resets its override on init; re-send it on the next apply.
    s_override_valid = false;
}

cyd_display_policy_t cyd_display_policy_get(void) {
    policy_lock();
    if (!s_loaded) {
        policy_load_locked();
    }
    const cyd_display_policy_t policy = s_policy;
    policy_unlock();
    return policy;
}

bool cyd_display_policy_set(const cyd_display_policy_t *policy, char *err, size_t err_cap) {
    if (policy == NULL) {
        if (err != NULL && err_cap > 0) snprintf(err, err_cap, "display policy is missing");
        return false;
    }
    if (policy->tz_offset_min < CYD_POLICY_TZ_MIN || policy->tz_offset_min > CYD_POLICY_TZ_MAX) {
        if (err != NULL && err_cap > 0) snprintf(err, err_cap, "tzOffsetMin must be -720..840");
        return false;
    }
    if (policy->quiet_from_min >= CYD_POLICY_DAY_MINUTES ||
        policy->quiet_to_min >= CYD_POLICY_DAY_MINUTES ||
        policy->quiet_from_min == policy->quiet_to_min) {
        if (err != NULL && err_cap > 0) {
            snprintf(err, err_cap, "quiet window must be 00:00..23:59 and start != end");
        }
        return false;
    }
    if (policy->quiet_brightness > 100) {
        if (err != NULL && err_cap > 0) {
            snprintf(err, err_cap, "quietBrightness must be 0..100");
        }
        return false;
    }
    if (policy->day_theme > CYD_THEME_CONTRAST || policy->night_theme > CYD_THEME_CONTRAST) {
        if (err != NULL && err_cap > 0) snprintf(err, err_cap, "unknown theme");
        return false;
    }
    policy_lock();
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        policy_unlock();
        if (err != NULL && err_cap > 0) snprintf(err, err_cap, "cannot store display policy");
        return false;
    }
    // Best-effort like the brightness key: a partial NVS failure leaves the previously committed
    // entries and the in-RAM policy untouched (nvs_commit is skipped on an error).
    esp_err_t result = nvs_set_i32(handle, KEY_TZ, (int32_t)policy->tz_offset_min);
    if (result == ESP_OK) result = nvs_set_u8(handle, KEY_QUIET, policy->quiet_enabled ? 1 : 0);
    if (result == ESP_OK) result = nvs_set_u16(handle, KEY_QFROM, policy->quiet_from_min);
    if (result == ESP_OK) result = nvs_set_u16(handle, KEY_QTO, policy->quiet_to_min);
    if (result == ESP_OK) result = nvs_set_u8(handle, KEY_QBRI, policy->quiet_brightness);
    if (result == ESP_OK) result = nvs_set_u8(handle, KEY_TSCHED, policy->theme_schedule ? 1 : 0);
    if (result == ESP_OK) result = nvs_set_u8(handle, KEY_DAY, (uint8_t)policy->day_theme);
    if (result == ESP_OK) result = nvs_set_u8(handle, KEY_NIGHT, (uint8_t)policy->night_theme);
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    if (result != ESP_OK) {
        policy_unlock();
        ESP_LOGW(TAG, "cannot persist display policy: %s", esp_err_to_name(result));
        if (err != NULL && err_cap > 0) snprintf(err, err_cap, "cannot store display policy");
        return false;
    }
    s_policy = *policy;
    s_loaded = true;
    // A new policy supersedes a wake override from the previous quiet window.
    s_awake_override = false;
    policy_unlock();
    return true;
}

void cyd_display_policy_note_brightness(uint8_t percent) {
    policy_lock();
    s_user_brightness = cyd_status_clamp_percent(percent);
    s_user_valid = true;
    // An explicit brightness change inside a quiet window wakes the panel for the rest of that
    // window; the cache is invalidated so the next tick re-writes the PWM to the new target.
    if (s_last_quiet) {
        s_awake_override = true;
    }
    s_output_valid = false;
    policy_unlock();
}

void cyd_display_policy_apply(void) {
    policy_lock();
    if (!s_loaded) {
        policy_load_locked();
    }
    if (!s_user_valid) {
        s_user_brightness = cyd_status_brightness_load();
        s_user_valid = true;
    }
    const cyd_display_policy_t policy = s_policy;
    const uint8_t user_brightness = s_user_brightness;
    const bool awake = s_awake_override;
    policy_unlock();

    const bool synced = cyd_clock_synced();
    const uint32_t epoch = synced ? cyd_clock_epoch() : 0;
    const uint16_t now_min = synced ? cyd_policy_local_minute(epoch, policy.tz_offset_min) : 0;
    const bool quiet = policy.quiet_enabled && synced &&
                       cyd_policy_in_quiet(policy.quiet_from_min, policy.quiet_to_min, now_min);

    cyd_prompt_t prompt;
    const bool pending = cyd_prompt_snapshot(&prompt) && prompt.active;
    // Awaiting a quiet end clears the wake override; an ask still overrides the dimming.
    const bool keep_awake = awake && quiet;
    const uint8_t target = (quiet && !pending && !keep_awake)
                               ? cyd_policy_brightness(&policy, true, now_min, user_brightness, false)
                               : user_brightness;

    cyd_theme_t theme = CYD_THEME_SLATE;
    const bool override = cyd_policy_theme_override(&policy, synced, now_min, &theme);

    bool write_backlight = false;
    bool send_override = false;
    policy_lock();
    s_last_quiet = quiet;
    s_awake_override = keep_awake;
    if (!s_output_valid || target != s_output_brightness) {
        s_output_brightness = target;
        s_output_valid = true;
        write_backlight = true;
    }
    if (!s_override_valid || override != s_override_active ||
        (override && theme != s_override_theme)) {
        s_override_valid = true;
        s_override_active = override;
        s_override_theme = theme;
        send_override = true;
    }
    policy_unlock();

    if (write_backlight) {
        cyd_display_backlight(target);
    }
    if (send_override) {
        // The renderer takes the LVGL lock itself; if it cannot, forget the cache so the next tick
        // retries instead of leaving a stale theme.
        if (!cyd_ui_set_theme_override(override, theme)) {
            policy_lock();
            s_override_valid = false;
            policy_unlock();
        }
    }
}
