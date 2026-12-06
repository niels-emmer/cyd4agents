#include "status.h"

#include <string.h>

#include "board.h"
#include "display/display.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "events.h"
#include "ha.h"
#include "model.h"
#include "net/wifi.h"
#include "nvs.h"

static const char *TAG = "status";

// Same namespace as the other device config (wifi.c/provision.c) so one NVS partition holds all
// settings. The key is tiny; NVS keys are limited to 15 chars.
#define NVS_NAMESPACE "cyd"
#define KEY_BRIGHTNESS "bright"

// The RGB refresh is a timer callback, not a task: it only reads state that other modules already
// keep and writes three LEDC duties. No polling thread is added.
#define LED_TICK_MS 500
// status init runs before model/events init (app_main order), so ignore the first moments of boot
// rather than touch an uninitialised events mutex.
#define LED_BOOT_GRACE_MS 2500
#define AGENT_FLASH_MS 1000
#define HEAP_LOG_INTERVAL_MS 10000

static esp_timer_handle_t s_tick;
static volatile bool s_error;
static volatile uint32_t s_agent_flash_until_ms;
static bool s_led_valid;
static cyd_led_semantic_t s_led_last;
static bool s_seen_struct_gen;
static uint32_t s_last_struct_gen;
static uint32_t s_last_heap_log_ms;

static uint32_t now_ms(void) {
    return (uint32_t)(esp_timer_get_time() / 1000);
}

// Active low: a channel value of 0 is full brightness, so the duty written is the inverse.
static void write_rgb(cyd_rgb_t colour) {
    const ledc_channel_t channels[3] = {LEDC_CHANNEL_1, LEDC_CHANNEL_2, LEDC_CHANNEL_3};
    const uint32_t values[3] = {colour.r, colour.g, colour.b};
    for (int i = 0; i < 3; i++) {
        ledc_set_duty(LEDC_LOW_SPEED_MODE, channels[i], (uint32_t)(255 - values[i]));
        ledc_update_duty(LEDC_LOW_SPEED_MODE, channels[i]);
    }
}

// Write only on a real change; the refresh runs twice a second and most calls are no-ops.
static void apply_semantic(cyd_led_semantic_t semantic) {
    if (s_led_valid && s_led_last == semantic) {
        return;
    }
    write_rgb(cyd_status_rgb_for(semantic));
    s_led_last = semantic;
    s_led_valid = true;
}

// Persist the backlight percent so a reboot keeps the chosen brightness (F7). Best-effort: an NVS
// failure is logged and swallowed, never fatal to a brightness change.
void cyd_status_brightness_save(uint8_t percent) {
    const uint8_t value = cyd_status_clamp_percent(percent);
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        ESP_LOGW(TAG, "could not open NVS to save brightness");
        return;
    }
    if (nvs_set_u8(handle, KEY_BRIGHTNESS, value) == ESP_OK) {
        nvs_commit(handle);
    }
    nvs_close(handle);
}

uint8_t cyd_status_brightness_load(void) {
    nvs_handle_t handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return 100;
    }
    uint8_t value = 100;
    const esp_err_t result = nvs_get_u8(handle, KEY_BRIGHTNESS, &value);
    nvs_close(handle);
    if (result != ESP_OK) {
        return 100;
    }
    return cyd_status_clamp_percent(value);
}

// --- heap guard --------------------------------------------------------------------------------

cyd_heap_level_t cyd_heap_guard_level_now(void) {
    return cyd_heap_level(heap_caps_get_free_size(MALLOC_CAP_8BIT),
                          heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

static void heap_warn_rate_limited(cyd_heap_level_t level, const char *operation) {
    const uint32_t now = now_ms();
    // `s_last_heap_log_ms == 0` logs the first occurrence immediately (0 is a valid timestamp only
    // right at boot, which is fine to log once).
    if (s_last_heap_log_ms != 0 && (uint32_t)(now - s_last_heap_log_ms) < HEAP_LOG_INTERVAL_MS) {
        return;
    }
    s_last_heap_log_ms = now;
    const char *name = level == CYD_HEAP_CRITICAL ? "critical" : "low";
    ESP_LOGW(TAG, "heap guard %s op=%s free=%u block=%u", name, operation != NULL ? operation : "?",
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_8BIT),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));
}

bool cyd_heap_guard_admit(const char *operation) {
    const cyd_heap_level_t level = cyd_heap_guard_level_now();
    if (level == CYD_HEAP_OK) {
        return true;
    }
    heap_warn_rate_limited(level, operation);
    return false;
}

const char *cyd_heap_guard_error(void) {
    return "insufficient memory (heap guard)";
}

// --- LED ----------------------------------------------------------------------------------------

void cyd_status_refresh(void) {
    const uint32_t now = now_ms();
    if (now < LED_BOOT_GRACE_MS) {
        apply_semantic(CYD_LED_IDLE);
        return;
    }

    // A new screen push (screen_set / a compiled screen) is the visible sign of an agent call. Value
    // patches from the HA poller change rev but not struct_gen, so a live sensor does not flash blue.
    const uint32_t gen = cyd_model_struct_gen();
    if (s_seen_struct_gen && gen != s_last_struct_gen) {
        s_agent_flash_until_ms = now + AGENT_FLASH_MS;
    }
    s_last_struct_gen = gen;
    s_seen_struct_gen = true;

    const bool flash = s_agent_flash_until_ms != 0 && (int32_t)(s_agent_flash_until_ms - now) > 0;

    cyd_prompt_t prompt;
    const bool pending = cyd_prompt_snapshot(&prompt) && prompt.active;

    const cyd_heap_level_t heap = cyd_heap_guard_level_now();
    if (heap != CYD_HEAP_OK) {
        heap_warn_rate_limited(heap, "status");
    }

    // A critical heap is a visible error state: the LED turns red even as the handlers that consult
    // cyd_heap_guard_admit() refuse heavy work.
    const cyd_led_semantic_t semantic = cyd_status_resolve(
        s_error || heap == CYD_HEAP_CRITICAL, cyd_ha_configured(), cyd_ha_connected(), pending,
        flash, cyd_wifi_state() == CYD_WIFI_CONNECTING);
    apply_semantic(semantic);
}

static void led_tick(void *arg) {
    (void)arg;
    cyd_status_refresh();
}

void cyd_status_note_agent_call(void) {
    s_agent_flash_until_ms = now_ms() + AGENT_FLASH_MS;
}

void cyd_status_note_error(void) {
    s_error = true;
}

void cyd_status_clear_error(void) {
    s_error = false;
}

void cyd_status_init(void) {
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    const int pins[3] = {BOARD_LED_R_GPIO, BOARD_LED_G_GPIO, BOARD_LED_B_GPIO};
    const ledc_channel_t channels[3] = {LEDC_CHANNEL_1, LEDC_CHANNEL_2, LEDC_CHANNEL_3};
    for (int i = 0; i < 3; i++) {
        const ledc_channel_config_t channel = {
            .gpio_num = pins[i],
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel = channels[i],
            .timer_sel = LEDC_TIMER_0,
            .duty = 255, // off
            .hpoint = 0,
        };
        ESP_ERROR_CHECK(ledc_channel_config(&channel));
    }
    // F7: the display sets the backlight to 100 % on init; restore the persisted value over it. No
    // stored key means 100 %, which is the same default the display already applied.
    const uint8_t brightness = cyd_status_brightness_load();
    cyd_display_backlight(brightness);

    if (s_tick == NULL) {
        const esp_timer_create_args_t args = {
            .callback = led_tick,
            .name = "status-led",
        };
        ESP_ERROR_CHECK(esp_timer_create(&args, &s_tick));
    }
    esp_timer_stop(s_tick);
    ESP_ERROR_CHECK(esp_timer_start_periodic(s_tick, (uint64_t)LED_TICK_MS * 1000));

    ESP_LOGI(TAG, "status led ready (backlight %u%%)", (unsigned)brightness);
}

void cyd_status_set(cyd_status_t status) {
    switch (status) {
        case CYD_STATUS_CONNECTED:
        case CYD_STATUS_IDLE:
            apply_semantic(CYD_LED_IDLE);
            break;
        case CYD_STATUS_PROMPT:
            apply_semantic(CYD_LED_PROMPT);
            break;
        case CYD_STATUS_AGENT:
            apply_semantic(CYD_LED_AGENT);
            break;
        case CYD_STATUS_ERROR:
        default:
            apply_semantic(CYD_LED_ERROR);
            break;
    }
}
