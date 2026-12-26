/**
 * Device-free renderer for cyd4agents.
 *
 * Runs the firmware's *own* row renderer (`ui/ui.c`) against a host build of LVGL, fed by the same
 * screen model (`model/model.c` + `model/model_json.c`) and interaction state (`events/events.c`) the
 * device uses. It writes the framebuffer as raw RGB565 — the bytes a panel flush carries — which the
 * Node helper converts to PNG. One converter produces both the reference and the current image, so a
 * difference is a real difference and not two encoders disagreeing.
 *
 * It is not a hardware emulator: the fonts, colour depth and LVGL version match, the panel does not.
 * What it buys is a visual gate that runs in CI with no board, no ESP-IDF and no Docker.
 *
 * Fixture format (JSON object):
 *
 *   {
 *     "status": { "wifi": true, "ip": "192.168.1.50", "ha": false, "heap": 79 },
 *     "screen": { "title": "Home", "rows": [ ... ] },        // a real screen_set document
 *     "alert":  { "title": "...", "body": "...", "tone": "err", "sticky": true },
 *     "prompt": { "agent": "Claude", "question": "...", "urgent": true,
 *                 "options": [ { "id": "yes", "label": "Yes", "tone": "ok" } ] }
 *   }
 *
 * Every key except "screen" is optional. Unknown keys are skipped.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board.h"
#include "events.h"
#include "json.h"
#include "lvgl.h"
#include "model.h"
#include "ui.h"

#define FIXTURE_CAP 16384

static uint8_t s_frame[BOARD_LCD_H_RES * BOARD_LCD_V_RES * 2];

static void flush_cb(lv_display_t *display, const lv_area_t *area, uint8_t *px_map) {
    const int32_t width = lv_area_get_width(area);
    const int32_t height = lv_area_get_height(area);
    for (int32_t row = 0; row < height; row++) {
        uint8_t *dst = s_frame + (((size_t)(area->y1 + row) * BOARD_LCD_H_RES + (size_t)area->x1) * 2);
        memcpy(dst, px_map + (size_t)row * (size_t)width * 2, (size_t)width * 2);
    }
    lv_display_flush_ready(display);
}

typedef struct {
    // status strip (defaults are a plausible live board)
    bool wifi;
    char ip[16];
    char hostname[33];
    bool ha;
    int heap_kb;
    char ssid[33];
    long uptime_sec;
    int free_block_kb;
    char fw[16];
    char ha_url[97];
    int16_t tz_offset_min;
    bool status_modal;
    char climate_modal[CYD_ID_LEN];
    char entity_modal[CYD_ID_LEN];
    char message_modal[CYD_ID_LEN];
    char timer_modal[CYD_ID_LEN];
    // Optional timer state fixture: { "id": "tea", "state": "running|paused|done", "elapsed": 45 }
    char timer_id[CYD_ID_LEN];
    char timer_state[12];
    long timer_elapsed;
    long epoch; // wall-clock fixture value for clock/message rows (0 = unsynced)

    // screen sub-document span, pointing into the fixture buffer
    const char *screen;
    size_t screen_len;

    bool have_alert;
    char alert_title[CYD_ALERT_TITLE_LEN];
    char alert_body[CYD_ALERT_BODY_LEN];
    cyd_tone_t alert_tone;
    bool alert_sticky;
    long alert_ms;

    bool have_prompt;
    char prompt_agent[CYD_AGENT_LEN];
    char prompt_question[CYD_PROMPT_QUESTION_LEN];
    bool prompt_urgent;
    int option_count;
    cyd_prompt_option_t options[CYD_PROMPT_OPTIONS];
} fixture_t;

static void fixture_defaults(fixture_t *fx) {
    memset(fx, 0, sizeof(*fx));
    fx->wifi = true;
    snprintf(fx->ip, sizeof(fx->ip), "192.168.1.50");
    snprintf(fx->hostname, sizeof(fx->hostname), "cyd4agents");
    fx->heap_kb = 79;
    fx->free_block_kb = 57;
    snprintf(fx->fw, sizeof(fx->fw), "0.1.0");
    fx->alert_tone = CYD_TONE_WARN;
    fx->alert_ms = 6000;
}

static bool read_text(const char *path, cyd_json_t *json) {
    FILE *file = fopen(path, "rb");
    if (file == NULL) {
        fprintf(stderr, "cannot open %s\n", path);
        return false;
    }
    static char document[FIXTURE_CAP];
    const size_t len = fread(document, 1, sizeof(document), file);
    fclose(file);
    cyd_json_init(json, document, len);
    return true;
}

static bool parse_status(cyd_json_t *json, fixture_t *fx) {
    if (!cyd_json_eat(json, '{')) return false;
    while (cyd_json_peek(json) != '}') {
        char name[24];
        if (!cyd_json_member(json, name, sizeof(name))) return false;
        if (strcmp(name, "wifi") == 0) {
            cyd_json_bool(json, &fx->wifi);
        } else if (strcmp(name, "ha") == 0) {
            cyd_json_bool(json, &fx->ha);
        } else if (strcmp(name, "ip") == 0) {
            cyd_json_string(json, fx->ip, sizeof(fx->ip));
        } else if (strcmp(name, "hostname") == 0) {
            cyd_json_string(json, fx->hostname, sizeof(fx->hostname));
        } else if (strcmp(name, "heap") == 0) {
            long value = 0;
            if (cyd_json_int(json, &value)) fx->heap_kb = (int)value;
        } else if (strcmp(name, "ssid") == 0) {
            cyd_json_string(json, fx->ssid, sizeof(fx->ssid));
        } else if (strcmp(name, "uptimeSec") == 0) {
            long value = 0;
            if (cyd_json_int(json, &value)) fx->uptime_sec = value;
        } else if (strcmp(name, "freeBlock") == 0) {
            long value = 0;
            if (cyd_json_int(json, &value)) fx->free_block_kb = (int)value;
        } else if (strcmp(name, "fw") == 0) {
            cyd_json_string(json, fx->fw, sizeof(fx->fw));
        } else if (strcmp(name, "haUrl") == 0) {
            cyd_json_string(json, fx->ha_url, sizeof(fx->ha_url));
        } else if (strcmp(name, "tzOffsetMin") == 0) {
            long value = 0;
            if (cyd_json_int(json, &value)) fx->tz_offset_min = (int16_t)value;
        } else if (!cyd_json_skip(json)) {
            return false;
        }
        if (!cyd_json_eat(json, ',')) break;
    }
    return cyd_json_eat(json, '}');
}

static bool parse_alert(cyd_json_t *json, fixture_t *fx) {
    if (!cyd_json_eat(json, '{')) return false;
    fx->have_alert = true;
    while (cyd_json_peek(json) != '}') {
        char name[24];
        if (!cyd_json_member(json, name, sizeof(name))) return false;
        if (strcmp(name, "title") == 0) {
            cyd_json_string(json, fx->alert_title, sizeof(fx->alert_title));
        } else if (strcmp(name, "body") == 0) {
            cyd_json_string(json, fx->alert_body, sizeof(fx->alert_body));
        } else if (strcmp(name, "tone") == 0) {
            char text[16] = "";
            cyd_json_string(json, text, sizeof(text));
            fx->alert_tone = cyd_tone_parse(text);
        } else if (strcmp(name, "sticky") == 0) {
            cyd_json_bool(json, &fx->alert_sticky);
        } else if (strcmp(name, "timeoutMs") == 0) {
            long value = 0;
            if (cyd_json_int(json, &value)) fx->alert_ms = value;
        } else if (!cyd_json_skip(json)) {
            return false;
        }
        if (!cyd_json_eat(json, ',')) break;
    }
    return cyd_json_eat(json, '}');
}

static bool parse_options(cyd_json_t *json, fixture_t *fx) {
    if (!cyd_json_eat(json, '[')) return false;
    while (cyd_json_peek(json) != ']' && fx->option_count < CYD_PROMPT_OPTIONS) {
        if (!cyd_json_eat(json, '{')) return false;
        cyd_prompt_option_t *option = &fx->options[fx->option_count];
        memset(option, 0, sizeof(*option));
        while (cyd_json_peek(json) != '}') {
            char name[24];
            if (!cyd_json_member(json, name, sizeof(name))) return false;
            if (strcmp(name, "id") == 0) {
                cyd_json_string(json, option->id, sizeof(option->id));
            } else if (strcmp(name, "label") == 0) {
                cyd_json_string(json, option->label, sizeof(option->label));
            } else if (strcmp(name, "tone") == 0) {
                char text[16] = "";
                cyd_json_string(json, text, sizeof(text));
                option->tone = cyd_tone_parse(text);
            } else if (!cyd_json_skip(json)) {
                return false;
            }
            if (!cyd_json_eat(json, ',')) break;
        }
        if (!cyd_json_eat(json, '}')) return false;
        fx->option_count++;
        if (!cyd_json_eat(json, ',')) break;
    }
    return cyd_json_eat(json, ']');
}

static bool parse_prompt(cyd_json_t *json, fixture_t *fx) {
    if (!cyd_json_eat(json, '{')) return false;
    fx->have_prompt = true;
    while (cyd_json_peek(json) != '}') {
        char name[24];
        if (!cyd_json_member(json, name, sizeof(name))) return false;
        if (strcmp(name, "agent") == 0) {
            cyd_json_string(json, fx->prompt_agent, sizeof(fx->prompt_agent));
        } else if (strcmp(name, "question") == 0) {
            cyd_json_string(json, fx->prompt_question, sizeof(fx->prompt_question));
        } else if (strcmp(name, "urgent") == 0) {
            cyd_json_bool(json, &fx->prompt_urgent);
        } else if (strcmp(name, "options") == 0) {
            if (!parse_options(json, fx)) return false;
        } else if (!cyd_json_skip(json)) {
            return false;
        }
        if (!cyd_json_eat(json, ',')) break;
    }
    return cyd_json_eat(json, '}');
}

static bool parse_timer(cyd_json_t *json, fixture_t *fx) {
    if (!cyd_json_eat(json, '{')) return false;
    while (cyd_json_peek(json) != '}') {
        char name[24];
        if (!cyd_json_member(json, name, sizeof(name))) return false;
        if (strcmp(name, "id") == 0) {
            cyd_json_string(json, fx->timer_id, sizeof(fx->timer_id));
        } else if (strcmp(name, "state") == 0) {
            cyd_json_string(json, fx->timer_state, sizeof(fx->timer_state));
        } else if (strcmp(name, "elapsed") == 0) {
            long value = 0;
            if (cyd_json_int(json, &value)) fx->timer_elapsed = value;
        } else if (!cyd_json_skip(json)) {
            return false;
        }
        if (!cyd_json_eat(json, ',')) break;
    }
    return cyd_json_eat(json, '}');
}

static bool parse_fixture(cyd_json_t *json, fixture_t *fx) {
    if (!cyd_json_eat(json, '{')) return false;
    while (cyd_json_peek(json) != '}') {
        char name[24];
        if (!cyd_json_member(json, name, sizeof(name))) return false;
        if (strcmp(name, "status") == 0) {
            if (!parse_status(json, fx)) return false;
        } else if (strcmp(name, "screen") == 0) {
            if (!cyd_json_raw(json, &fx->screen, &fx->screen_len)) return false;
        } else if (strcmp(name, "alert") == 0) {
            if (!parse_alert(json, fx)) return false;
        } else if (strcmp(name, "prompt") == 0) {
            if (!parse_prompt(json, fx)) return false;
        } else if (strcmp(name, "statusModal") == 0) {
            cyd_json_bool(json, &fx->status_modal);
        } else if (strcmp(name, "climateModal") == 0) {
            cyd_json_string(json, fx->climate_modal, sizeof(fx->climate_modal));
        } else if (strcmp(name, "entityModal") == 0) {
            cyd_json_string(json, fx->entity_modal, sizeof(fx->entity_modal));
        } else if (strcmp(name, "messageModal") == 0) {
            cyd_json_string(json, fx->message_modal, sizeof(fx->message_modal));
        } else if (strcmp(name, "timerModal") == 0) {
            cyd_json_string(json, fx->timer_modal, sizeof(fx->timer_modal));
        } else if (strcmp(name, "timer") == 0) {
            if (!parse_timer(json, fx)) return false;
        } else if (strcmp(name, "epoch") == 0) {
            long value = 0;
            if (cyd_json_int(json, &value)) fx->epoch = value;
        } else if (!cyd_json_skip(json)) {
            return false;
        }
        if (!cyd_json_eat(json, ',')) break;
    }
    return cyd_json_eat(json, '}');
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "usage: %s <fixture.json> <out.rgb565>\n", argv[0]);
        return 2;
    }

    cyd_json_t json;
    if (!read_text(argv[1], &json)) return 1;

    fixture_t fx;
    fixture_defaults(&fx);
    if (!parse_fixture(&json, &fx)) {
        fprintf(stderr, "fixture is not a valid JSON object\n");
        return 1;
    }
    if (fx.screen == NULL) {
        fprintf(stderr, "fixture has no \"screen\" object\n");
        return 1;
    }

    // Build the state the UI reads, through the same modules the device uses.
    cyd_model_init();
    cyd_events_init();
    if (fx.epoch > 0) {
        extern void stub_set_epoch(uint32_t epoch);
        stub_set_epoch((uint32_t)fx.epoch);
    }

    char err[96] = {0};
    const esp_err_t set = cyd_model_set_json(fx.screen, fx.screen_len, err, sizeof(err));
    if (set != ESP_OK) {
        fprintf(stderr, "screen rejected by the device decoder: %s\n", err);
        return 1;
    }
    // Timer fixture state: drive the real control path with a synthetic monotonic/epoch clock so a
    // running/paused/done countdown renders exactly as the device would show it.
    if (fx.timer_id[0] != '\0' && fx.timer_state[0] != '\0' &&
        strcmp(fx.timer_state, "idle") != 0) {
        extern void stub_advance_us(int64_t delta_us);
        cyd_model_timer_control(fx.timer_id, CYD_TIMER_OP_START, cyd_events_now_ms(), NULL);
        if (strcmp(fx.timer_state, "running") == 0) {
            stub_advance_us((int64_t)fx.timer_elapsed * 1000000LL);
        } else if (strcmp(fx.timer_state, "paused") == 0) {
            stub_advance_us((int64_t)fx.timer_elapsed * 1000000LL);
            cyd_model_timer_control(fx.timer_id, CYD_TIMER_OP_PAUSE, cyd_events_now_ms(), NULL);
        } else if (strcmp(fx.timer_state, "done") == 0) {
            stub_advance_us(25LL * 3600LL * 1000000LL);
            char done[CYD_ID_LEN];
            cyd_model_timer_tick(cyd_events_now_ms(), done, sizeof(done));
        }
    }
    if (fx.have_alert) {
        cyd_alerts_add(NULL, fx.alert_title, fx.alert_body, fx.alert_tone, fx.alert_sticky,
                       (uint32_t)fx.alert_ms);
    }
    if (fx.have_prompt) {
        cyd_prompt_t created;
        char perr[64] = {0};
        if (!cyd_prompt_ask(fx.prompt_agent, fx.prompt_question, fx.options, fx.option_count,
                            fx.prompt_urgent, &created, perr, sizeof(perr))) {
            fprintf(stderr, "prompt rejected: %s\n", perr);
            return 1;
        }
    }

    // Host display: one full frame, no panel, no partial bands.
    lv_init();
    lv_display_t *display = lv_display_create(BOARD_LCD_H_RES, BOARD_LCD_V_RES);
    static uint8_t draw_buf[BOARD_LCD_H_RES * BOARD_LCD_V_RES * 2];
    lv_display_set_buffers(display, draw_buf, NULL, sizeof(draw_buf), LV_DISPLAY_RENDER_MODE_FULL);
    lv_display_set_flush_cb(display, flush_cb);

    // The UI builds off the model, then the strip is painted from the reported status.
    cyd_ui_init();
    cyd_ui_status_t status = {.wifi = fx.wifi,
                              .ha = fx.ha,
                              .heap_kb = fx.heap_kb,
                              .uptime_sec = (uint32_t)fx.uptime_sec,
                              .free_block_kb = fx.free_block_kb};
    snprintf(status.ip, sizeof(status.ip), "%s", fx.ip);
    snprintf(status.hostname, sizeof(status.hostname), "%s", fx.hostname);
    snprintf(status.ssid, sizeof(status.ssid), "%s", fx.ssid);
    snprintf(status.fw, sizeof(status.fw), "%s", fx.fw);
    snprintf(status.ha_url, sizeof(status.ha_url), "%s", fx.ha_url);
    status.tz_offset_min = fx.tz_offset_min;
    cyd_ui_set_status(&status);
    if (fx.status_modal) {
        cyd_ui_open_status_modal();
    }
    cyd_ui_sync(false);

    if (fx.climate_modal[0] != '\0') {
        static cyd_screen_t view;
        cyd_model_snapshot(&view);
        for (int i = 0; i < view.row_count; i++) {
            if (strcmp(view.rows[i].id, fx.climate_modal) == 0) {
                cyd_ui_open_climate_modal(&view.rows[i]);
                break;
            }
        }
    }
    if (fx.entity_modal[0] != '\0') {
        static cyd_screen_t view;
        cyd_model_snapshot(&view);
        for (int i = 0; i < view.row_count; i++) {
            if (strcmp(view.rows[i].id, fx.entity_modal) == 0) {
                cyd_ui_open_entity_modal(&view.rows[i]);
                break;
            }
        }
    }
    if (fx.message_modal[0] != '\0') {
        static cyd_screen_t view;
        cyd_model_snapshot(&view);
        for (int i = 0; i < view.row_count; i++) {
            if (strcmp(view.rows[i].id, fx.message_modal) == 0) {
                cyd_ui_open_message_modal(&view.rows[i]);
                break;
            }
        }
    }
    if (fx.timer_modal[0] != '\0') {
        static cyd_screen_t view;
        cyd_model_snapshot(&view);
        for (int i = 0; i < view.row_count; i++) {
            if (strcmp(view.rows[i].id, fx.timer_modal) == 0) {
                cyd_ui_open_timer_modal(&view.rows[i]);
                break;
            }
        }
    }

    // Run the deferred work (async deletes) and force one complete refresh.
    lv_timer_handler();
    lv_refr_now(display);

    FILE *out = fopen(argv[2], "wb");
    if (out == NULL) {
        fprintf(stderr, "cannot write %s\n", argv[2]);
        return 1;
    }
    fwrite(s_frame, 1, sizeof(s_frame), out);
    fclose(out);

    cyd_screen_t view;
    cyd_model_snapshot(&view);
    printf("rendered %s: %dx%d, %d rows -> %s\n", argv[1], BOARD_LCD_H_RES, BOARD_LCD_V_RES,
           view.row_count, argv[2]);
    return 0;
}
