#include "status.h"

#include "board.h"
#include "display/display.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "nvs.h"

static const char *TAG = "status";

// Same namespace as the other device config (wifi.c/provision.c) so one NVS partition holds all
// settings. The key is tiny; NVS keys are limited to 15 chars.
#define NVS_NAMESPACE "cyd"
#define KEY_BRIGHTNESS "bright"

typedef struct {
    uint32_t red;
    uint32_t green;
    uint32_t blue;
} rgb_t;

// Active low: a channel value of 0 is full brightness, so the duty written is the inverse.
static void write_rgb(rgb_t colour) {
    const ledc_channel_t channels[3] = {LEDC_CHANNEL_1, LEDC_CHANNEL_2, LEDC_CHANNEL_3};
    const uint32_t values[3] = {colour.red, colour.green, colour.blue};
    for (int i = 0; i < 3; i++) {
        ledc_set_duty(LEDC_LOW_SPEED_MODE, channels[i], (uint32_t)(255 - values[i]));
        ledc_update_duty(LEDC_LOW_SPEED_MODE, channels[i]);
    }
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
    ESP_LOGI(TAG, "status led ready (backlight %u%%)", (unsigned)brightness);
}

void cyd_status_set(cyd_status_t status) {
    switch (status) {
        case CYD_STATUS_CONNECTED:
            write_rgb((rgb_t){.green = 24});
            break;
        case CYD_STATUS_ERROR:
            write_rgb((rgb_t){.red = 48});
            break;
        case CYD_STATUS_IDLE:
        default:
            write_rgb((rgb_t){.red = 4, .green = 4, .blue = 12});
            break;
    }
}
