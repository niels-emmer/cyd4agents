#include "capture.h"

#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "esp_lvgl_port.h"
#include "esp_log.h"

static const char *TAG = "capture";

#define FRAME_RGB565 ((size_t)BOARD_LCD_H_RES * BOARD_LCD_V_RES * 2)
#define OUT_CHUNK 6144

static lv_display_t *s_display;
static lv_display_flush_cb_t s_original_flush;
static volatile bool s_active;
static cyd_capture_write_t s_write;
static size_t s_pos;      // source bytes accepted (RGB565)
static size_t s_emitted;  // RGB888 bytes handed to the writer
// Output staging buffer, allocated for the duration of one capture and freed before the call
// returns. It is 6 KB and needed only by GET /debug/screen.ppm, so a permanent .bss reservation
// would cost every other request DRAM. A NULL allocation means the capture never starts.
static uint8_t *s_out;
static size_t s_out_len;

static void flush_out(void) {
    if (s_out_len > 0 && s_write != NULL) {
        s_write(s_out, s_out_len);
    }
    s_out_len = 0;
}

static void emit_rgb888(const uint8_t *data, size_t len) {
    for (size_t i = 0; i + 1 < len; i += 2) {
        const uint16_t pixel = (uint16_t)data[i] | ((uint16_t)data[i + 1] << 8);
        const uint8_t r = (uint8_t)((pixel >> 11) & 0x1F);
        const uint8_t g = (uint8_t)((pixel >> 5) & 0x3F);
        const uint8_t b = (uint8_t)(pixel & 0x1F);
        if (s_out_len + 3 > OUT_CHUNK) {
            flush_out();
        }
        s_out[s_out_len++] = (uint8_t)((r << 3) | (r >> 2));
        s_out[s_out_len++] = (uint8_t)((g << 2) | (g >> 4));
        s_out[s_out_len++] = (uint8_t)((b << 3) | (b >> 2));
    }
}

static void capture_flush(lv_display_t *display, const lv_area_t *area, uint8_t *px_map) {
    if (s_active) {
        const size_t width = (size_t)lv_area_get_width(area);
        const size_t rows = (size_t)lv_area_get_height(area);
        const size_t offset = ((size_t)area->y1 * BOARD_LCD_H_RES + (size_t)area->x1) * 2;
        size_t len = width * rows * 2;
        const uint8_t *data = px_map;
        // Skip anything already streamed; bridge gaps with black so offsets stay true.
        if (offset < s_pos) {
            const size_t held = s_pos - offset;
            if (held >= len) {
                goto downstream;
            }
            data += held;
            len -= held;
        } else if (offset > s_pos) {
            const size_t gap = offset - s_pos;
            static const uint8_t black[96] = {0};
            size_t left = gap;
            while (left > 0) {
                const size_t take = left < sizeof(black) ? left : sizeof(black);
                emit_rgb888(black, take);
                s_pos += take;
                s_emitted += take * 3 / 2;
                left -= take;
            }
        }
        if (s_pos + len > FRAME_RGB565) {
            len = FRAME_RGB565 - s_pos;
        }
        emit_rgb888(data, len);
        s_pos += len;
        s_emitted += len * 3 / 2;
    }
downstream:
    if (s_original_flush != NULL) {
        s_original_flush(display, area, px_map);
    }
}

void cyd_capture_init(lv_display_t *display) {
    if (display == NULL) {
        return;
    }
    s_display = display;
    s_original_flush = lv_display_get_flush_cb(display);
    lv_display_set_flush_cb(display, capture_flush);
    ESP_LOGI(TAG, "capture hook installed");
}

esp_err_t cyd_capture_stream(cyd_capture_write_t write) {
    if (s_display == NULL || write == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    // One checked 6 KB block, held only for this frame. The /debug/screen.ppm handler already
    // admitted the operation through the heap guard (largest-free-block floor >= 6 KB) and runs on
    // its own 14 KB task, so this failure is defensive: on ESP_ERR_NO_MEM nothing has been
    // streamed yet (s_active stays false), never a partial PPM.
    s_out = malloc(OUT_CHUNK);
    if (s_out == NULL) {
        ESP_LOGE(TAG, "capture buffer allocation failed");
        return ESP_ERR_NO_MEM;
    }
    if (!lvgl_port_lock(3000)) {
        free(s_out);
        s_out = NULL;
        return ESP_ERR_TIMEOUT;
    }
    s_write = write;
    s_pos = 0;
    s_emitted = 0;
    s_out_len = 0;
    s_active = true;
    lv_obj_invalidate(lv_screen_active());
    lv_refr_now(s_display);
    s_active = false;
    // Pad a partial final frame with black, then flush.
    while (s_pos < FRAME_RGB565) {
        static const uint8_t black[96] = {0};
        size_t left = FRAME_RGB565 - s_pos;
        const size_t take = left < sizeof(black) ? left : sizeof(black);
        emit_rgb888(black, take);
        s_pos += take;
        s_emitted += take * 3 / 2;
        left -= take;
    }
    flush_out();
    lvgl_port_unlock();
    free(s_out);
    s_out = NULL;
    ESP_LOGI(TAG, "captured %u RGB888 bytes", (unsigned)s_emitted);
    return s_emitted == FRAME_RGB565 * 3 / 2 ? ESP_OK : ESP_ERR_INVALID_SIZE;
}
