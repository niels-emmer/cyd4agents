#include "display.h"

#include "board.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "esp_check.h"
#include "esp_lcd_ili9341.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_log.h"
#include "esp_lvgl_port.h"

static const char *TAG = "display";

static esp_lcd_panel_handle_t s_panel;
static esp_lcd_panel_io_handle_t s_io;
static lv_display_t *s_display;

static void backlight_init(void) {
    const ledc_timer_config_t timer = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_8_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    const ledc_channel_config_t channel = {
        .gpio_num = BOARD_LCD_BL_GPIO,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&channel));
}

void cyd_display_backlight(uint8_t percent) {
    const int duty = (255 * (percent > 100 ? 100 : percent)) / 100;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

static lv_display_flush_cb_t s_downstream_flush;

// Horizontal mirror at the pixel level. MADCTL is inert on this unit, so the scan direction cannot be
// corrected in hardware; reversing each row and remapping the x-range of the flushed area is correct
// for full-width bands and for sub-rectangles alike.
static void mirror_flush(lv_display_t *display, const lv_area_t *area, uint8_t *px_map) {
    const int32_t width = lv_area_get_width(area);
    const int32_t height = lv_area_get_height(area);
    uint16_t *pixels = (uint16_t *)px_map;
    for (int32_t row = 0; row < height; row++) {
        uint16_t *line = pixels + (size_t)row * (size_t)width;
        for (int32_t x = 0; x < width / 2; x++) {
            const uint16_t swapped = line[x];
            line[x] = line[width - 1 - x];
            line[width - 1 - x] = swapped;
        }
    }
    lv_area_t mirrored = *area;
    mirrored.x1 = (int32_t)BOARD_LCD_H_RES - 1 - area->x2;
    mirrored.x2 = (int32_t)BOARD_LCD_H_RES - 1 - area->x1;
    if (s_downstream_flush != 0) {
        s_downstream_flush(display, &mirrored, px_map);
    }
}

esp_err_t cyd_display_init(void) {
    const spi_bus_config_t bus = {
        .sclk_io_num = BOARD_LCD_SCLK_GPIO,
        .mosi_io_num = BOARD_LCD_MOSI_GPIO,
        .miso_io_num = BOARD_LCD_MISO_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = BOARD_LCD_BUF_BYTES,
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO), TAG,
                        "display SPI bus init failed");

    esp_lcd_panel_io_handle_t io = 0;
    const esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = BOARD_LCD_DC_GPIO,
        .cs_gpio_num = BOARD_LCD_CS_GPIO,
        .pclk_hz = BOARD_LCD_PCLK_HZ,
        .lcd_cmd_bits = 8,
        .lcd_param_bits = 8,
        .spi_mode = 0,
        .trans_queue_depth = 10,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)SPI2_HOST, &io_config, &io),
                        TAG, "panel io init failed");
    s_io = io;

    // Classic CYD / Adafruit ILI9341 power, VCOM and gamma values. The component default table is
    // close, but on this panel it leaves the dark theme visibly lifted: blacks render as mid grey
    // ("washed out"). These are the values the board's own ESPHome model uses.
    const ili9341_lcd_init_cmd_t cyd_init_cmds[] = {
        {0xCF, (uint8_t[]){0x00, 0xC1, 0x30}, 3, 0},
        {0xED, (uint8_t[]){0x64, 0x03, 0x12, 0x81}, 4, 0},
        {0xE8, (uint8_t[]){0x85, 0x00, 0x78}, 3, 0},
        {0xCB, (uint8_t[]){0x39, 0x2C, 0x00, 0x34, 0x02}, 5, 0},
        {0xF7, (uint8_t[]){0x20}, 1, 0},
        {0xEA, (uint8_t[]){0x00, 0x00}, 2, 0},
        {0xC0, (uint8_t[]){0x23}, 1, 0},
        {0xC1, (uint8_t[]){0x10}, 1, 0},
        {0xC5, (uint8_t[]){0x3E, 0x28}, 2, 0},
        {0xC7, (uint8_t[]){0x86}, 1, 0},
        {0xB1, (uint8_t[]){0x00, 0x18}, 2, 0},
        {0xB6, (uint8_t[]){0x08, 0x82, 0x27}, 3, 0},
        {0xF2, (uint8_t[]){0x00}, 1, 0},
        {0x26, (uint8_t[]){0x01}, 1, 0},
        {0xE0, (uint8_t[]){0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1, 0x37, 0x07, 0x10, 0x03,
                           0x0E, 0x09, 0x00}, 15, 0},
        {0xE1, (uint8_t[]){0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1, 0x48, 0x08, 0x0F, 0x0C,
                           0x31, 0x36, 0x0F}, 15, 0},
    };
    const ili9341_vendor_config_t vendor_config = {
        .init_cmds = cyd_init_cmds,
        .init_cmds_size = sizeof(cyd_init_cmds) / sizeof(cyd_init_cmds[0]),
    };
    const esp_lcd_panel_dev_config_t panel_config = {
        .reset_gpio_num = -1, // the CYD wires no LCD reset pin
        // RGB, not BGR: with the wrong order the red marker bar renders blue, the signature of a
        // wrong colour-order bit.
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = (void *)&vendor_config,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_ili9341(io, &panel_config, &s_panel), TAG,
                        "ili9341 init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "panel reset failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "panel init failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_invert_color(s_panel, false), TAG, "invert failed");
    // Native orientation, no swap, no mirror: the framebuffer is 320x240 like the glass, so there is
    // no transform to get wrong. Rotation was only ever needed because the logical size disagreed
    // with the panel; matching them removes the whole class of bug.
    ESP_RETURN_ON_ERROR(esp_lcd_panel_swap_xy(s_panel, false), TAG, "swap_xy failed");
    // MADCTL has no visible effect on this unit: a raw 0x36 sweep through five candidates and both
    // esp_lcd_panel_mirror states all left the image unchanged. The horizontal flip is therefore done
    // in the flush path (the rotation flag below), which is software and cannot be ignored by the
    // panel. Keep the panel at its baseline access mode.
    ESP_RETURN_ON_ERROR(esp_lcd_panel_mirror(s_panel, false, false), TAG, "mirror failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_set_gap(s_panel, 0, 0), TAG, "gap failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_disp_on_off(s_panel, true), TAG, "display on failed");

    backlight_init();
    cyd_display_backlight(100);

    lvgl_port_cfg_t port_config = ESP_LVGL_PORT_INIT_CONFIG();
    port_config.task_priority = 4;
    // Tap handlers build a screen (a ~2 KB cyd_screen_t plus LVGL call depth) on this task.
    // 6 KB overflowed and reset the board; 10 KB leaves room for the largest local in the path.
    port_config.task_stack = 10240;
    port_config.task_affinity = 0;
    port_config.timer_period_ms = 5;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&port_config), TAG, "lvgl port init failed");

    const lvgl_port_display_cfg_t display_config = {
        .io_handle = io,
        .panel_handle = s_panel,
        .buffer_size = BOARD_LCD_H_RES * BOARD_LCD_BUF_LINES,
        .double_buffer = false,
        .hres = BOARD_LCD_H_RES,
        .vres = BOARD_LCD_V_RES,
        .monochrome = false,
        // The port's rotation flags are forwarded to esp_lcd_panel_mirror, i.e. to MADCTL, which this
        // panel ignores. The real correction is mirror_flush() below, applied to the pixels.
        .rotation = {.swap_xy = false, .mirror_x = false, .mirror_y = false},
        .flags = {.buff_dma = true, .swap_bytes = true},
    };
    s_display = lvgl_port_add_disp(&display_config);
    ESP_RETURN_ON_FALSE(s_display != 0, ESP_FAIL, TAG, "lvgl display registration failed");

    s_downstream_flush = lv_display_get_flush_cb(s_display);
    lv_display_set_flush_cb(s_display, mirror_flush);

    ESP_LOGI(TAG, "ili9341 %dx%d, %d-line buffer (%d bytes)", BOARD_LCD_H_RES, BOARD_LCD_V_RES,
             BOARD_LCD_BUF_LINES, BOARD_LCD_BUF_BYTES);
    return ESP_OK;
}

void cyd_display_set_madctl(uint8_t value) {
    if (s_io != 0) {
        esp_lcd_panel_io_tx_param(s_io, 0x36, &value, 1);
    }
}

lv_display_t *cyd_display_get(void) {
    return s_display;
}
