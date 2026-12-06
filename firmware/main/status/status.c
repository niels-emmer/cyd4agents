#include "status.h"

#include "board.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "status";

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
    ESP_LOGI(TAG, "status led ready");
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
