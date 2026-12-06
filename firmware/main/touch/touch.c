#include "touch.h"

#include "board.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_log.h"

static const char *TAG = "touch";
static spi_device_handle_t s_device;
static lv_indev_t *s_indev;
static int s_raw_x;
static int s_raw_y;
static bool s_have_raw;

// Defaults for a healthy CYD. Calibration is per device (INVARIANTS: never copy another board's
// numbers) and is refined from the raw values logged at debug level.
#ifndef XPT_RAW_X_MIN
#define XPT_RAW_X_MIN 280
#endif
#ifndef XPT_RAW_X_MAX
#define XPT_RAW_X_MAX 3860
#endif
#ifndef XPT_RAW_Y_MIN
#define XPT_RAW_Y_MIN 340
#endif
#ifndef XPT_RAW_Y_MAX
#define XPT_RAW_Y_MAX 3860
#endif

static bool xpt_read_axis(uint8_t command, int *value) {
    uint8_t tx[3] = {command, 0x00, 0x00};
    uint8_t rx[3] = {0};
    spi_transaction_t transaction = {
        .length = 8 * sizeof(tx),
        .tx_buffer = tx,
        .rx_buffer = rx,
    };
    if (spi_device_transmit(s_device, &transaction) != ESP_OK) {
        return false;
    }
    // The XPT2046 returns 12 bits, right-aligned behind one dummy bit.
    *value = (int)((((uint16_t)rx[1] << 8) | rx[2]) >> 3);
    return true;
}

static int map_axis(int raw, int raw_min, int raw_max, int extent) {
    if (raw_max <= raw_min) {
        return 0;
    }
    int mapped = (raw - raw_min) * extent / (raw_max - raw_min);
    if (mapped < 0) {
        mapped = 0;
    }
    if (mapped > extent - 1) {
        mapped = extent - 1;
    }
    return mapped;
}

static bool sample(int *out_x, int *out_y) {
    if (gpio_get_level(BOARD_TOUCH_IRQ_GPIO) != 0) {
        return false;
    }
    int raw_x = 0;
    int raw_y = 0;
    if (!xpt_read_axis(0x90, &raw_x) || !xpt_read_axis(0xD0, &raw_y)) {
        return false;
    }
    s_raw_x = raw_x;
    s_raw_y = raw_y;
    s_have_raw = true;

    // No mirror on X. The display's horizontal flip happens to the *pixels* (display.c,
    // mirror_flush), so LVGL's logical x already is the panel's physical x. An extra flip here made
    // every press land on the mirrored key: reported from hardware on 2026-11-22 — press top right,
    // top left fired. The calibration ranges below are the authority for axis direction; a board
    // whose film really is reversed needs its min/max swapped, not a second flip.
    *out_x = map_axis(raw_x, XPT_RAW_X_MIN, XPT_RAW_X_MAX, BOARD_LCD_H_RES);
    *out_y = map_axis(raw_y, XPT_RAW_Y_MIN, XPT_RAW_Y_MAX, BOARD_LCD_V_RES);
    return true;
}

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data) {
    (void)indev;
    int x = 0;
    int y = 0;
    static bool was_pressed;
    if (sample(&x, &y)) {
        data->point.x = (int32_t)x;
        data->point.y = (int32_t)y;
        data->state = LV_INDEV_STATE_PRESSED;
        // One line per touch, at INFO: a mirrored or rotated axis is invisible in a diff and obvious
        // in a coordinate pair. This is the log that would have caught the X flip immediately.
        if (!was_pressed) {
            ESP_LOGI(TAG, "down raw=(%d,%d) -> (%d,%d)", s_raw_x, s_raw_y, x, y);
        }
        was_pressed = true;
    } else {
        if (was_pressed) {
            ESP_LOGI(TAG, "up");
        }
        was_pressed = false;
        data->state = LV_INDEV_STATE_RELEASED;
    }
}

esp_err_t cyd_touch_init(void) {
    const spi_bus_config_t bus = {
        .sclk_io_num = BOARD_TOUCH_SCLK_GPIO,
        .mosi_io_num = BOARD_TOUCH_MOSI_GPIO,
        .miso_io_num = BOARD_TOUCH_MISO_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 16,
    };
    // Deliberately SPI3: the touch controller is on its own bus on this board.
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI3_HOST, &bus, SPI_DMA_DISABLED), TAG,
                        "touch SPI bus init failed");

    const spi_device_interface_config_t device_config = {
        .clock_speed_hz = BOARD_TOUCH_PCLK_HZ,
        .mode = 0,
        .spics_io_num = BOARD_TOUCH_CS_GPIO,
        .queue_size = 3,
    };
    ESP_RETURN_ON_ERROR(spi_bus_add_device(SPI3_HOST, &device_config, &s_device), TAG,
                        "touch SPI device add failed");

    const gpio_config_t irq = {
        .pin_bit_mask = 1ULL << BOARD_TOUCH_IRQ_GPIO,
        .mode = GPIO_MODE_INPUT,
        // GPIO36 is an input-only pad with no internal pull-up; the XPT2046 module pulls IRQ up.
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_RETURN_ON_ERROR(gpio_config(&irq), TAG, "touch IRQ gpio config failed");

    ESP_LOGI(TAG, "xpt2046 on SPI3, calibration x[%d,%d] y[%d,%d]", XPT_RAW_X_MIN, XPT_RAW_X_MAX,
             XPT_RAW_Y_MIN, XPT_RAW_Y_MAX);
    return ESP_OK;
}

void cyd_touch_attach(lv_display_t *display) {
    s_indev = lv_indev_create();
    lv_indev_set_type(s_indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(s_indev, touch_read_cb);
    lv_indev_set_display(s_indev, display);
}

bool cyd_touch_last_raw(int *x, int *y) {
    if (!s_have_raw) {
        return false;
    }
    *x = s_raw_x;
    *y = s_raw_y;
    return true;
}
