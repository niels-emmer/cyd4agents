// Guards the simulator fixtures against the one thing that would silently hollow out the visual
// gate: a fixture whose embedded screen document the real parser rejects. The simulator and the test
// share `sim/fixtures/*.json`; if someone edits a fixture into an invalid screen, this fails under
// `npm run fw:test` before the renderer can be blamed.
//
// It reads files, so it is run from the repository root (scripts/fw-test.sh does `cd` there).
#include <stdio.h>
#include <string.h>

#include "json.h"
#include "model.h"
#include "test.h"

static const char *const FIXTURES[] = {
    "sim/fixtures/default.json",
    "sim/fixtures/dense.json",
    "sim/fixtures/alert.json",
    "sim/fixtures/modal.json",
    "sim/fixtures/modal-long.json",
    "sim/fixtures/theme-slate.json",
    "sim/fixtures/theme-paper.json",
    "sim/fixtures/theme-contrast.json",
    "sim/fixtures/empty.json",
    "sim/fixtures/climate.json",
    "sim/fixtures/climate-modal.json",
    "sim/fixtures/multi-status.json",
    "sim/fixtures/scene-bar.json",
    "sim/fixtures/message.json",
    "sim/fixtures/message-modal.json",
    "sim/fixtures/status-modal.json",
    "sim/fixtures/dashboard.json",
    "sim/fixtures/entity.json",
    "sim/fixtures/entity-light-modal.json",
    "sim/fixtures/entity-modal.json",
    "sim/fixtures/entity-select-modal.json",
    "sim/fixtures/entity-number-modal.json",
    "sim/fixtures/timer.json",
    "sim/fixtures/timer-modal.json",
    "sim/fixtures/clock.json",
    "sim/fixtures/footer-stress.json",
};

static bool find_screen(const char *document, size_t len, const char **start, size_t *span_len) {
    cyd_json_t json;
    cyd_json_init(&json, document, len);
    if (!cyd_json_eat(&json, '{')) {
        return false;
    }
    while (cyd_json_peek(&json) != '}') {
        char name[32];
        if (!cyd_json_member(&json, name, sizeof(name))) {
            return false;
        }
        if (strcmp(name, "screen") == 0) {
            return cyd_json_raw(&json, start, span_len);
        }
        if (!cyd_json_skip(&json)) {
            return false;
        }
        if (!cyd_json_eat(&json, ',')) {
            break;
        }
    }
    return false;
}

int main(void) {
    static char document[16384];
    bool saw_status = false;
    bool saw_action = false;
    bool saw_toggle = false;
    bool saw_stepper = false;
    bool saw_divider = false;
    bool saw_slate = false;
    bool saw_paper = false;
    bool saw_contrast = false;
    bool saw_climate = false;
    bool saw_multi = false;
    bool saw_scene = false;
    bool saw_message = false;
    bool saw_entity = false;
    bool saw_timer = false;
    bool saw_clock = false;

    const int count = (int)(sizeof(FIXTURES) / sizeof(FIXTURES[0]));
    for (int i = 0; i < count; i++) {
        FILE *file = fopen(FIXTURES[i], "rb");
        CHECK(file != NULL);
        if (file == NULL) {
            continue;
        }
        const size_t len = fread(document, 1, sizeof(document), file);
        fclose(file);

        const char *screen = NULL;
        size_t screen_len = 0;
        CHECK(find_screen(document, len, &screen, &screen_len));
        if (screen == NULL) {
            fprintf(stderr, "  %s has no \"screen\" object\n", FIXTURES[i]);
            continue;
        }

        cyd_screen_t parsed;
        char err[96] = {0};
        const esp_err_t result = cyd_model_parse_json(screen, screen_len, &parsed, err, sizeof(err));
        CHECK(result == ESP_OK);
        if (result != ESP_OK) {
            fprintf(stderr, "  %s: %s\n", FIXTURES[i], err);
            continue;
        }

        CHECK(parsed.row_count >= 0 && parsed.row_count <= CYD_MAX_ROWS);
        switch (parsed.theme) {
            case CYD_THEME_SLATE: saw_slate = true; break;
            case CYD_THEME_PAPER: saw_paper = true; break;
            case CYD_THEME_CONTRAST: saw_contrast = true; break;
        }
        for (int row = 0; row < parsed.row_count; row++) {
            switch (parsed.rows[row].type) {
                case CYD_ROW_STATUS: saw_status = true; break;
                case CYD_ROW_ACTION: saw_action = true; break;
                case CYD_ROW_TOGGLE: saw_toggle = true; break;
                case CYD_ROW_STEPPER: saw_stepper = true; break;
                case CYD_ROW_DIVIDER: saw_divider = true; break;
                case CYD_ROW_CLIMATE:
                    saw_climate = true;
                    break;
                case CYD_ROW_MULTI_STATUS:
                    saw_multi = true;
                    break;
                case CYD_ROW_SCENE_BAR:
                    saw_scene = true;
                    break;
                case CYD_ROW_MESSAGE:
                    saw_message = true;
                    break;
                case CYD_ROW_ENTITY:
                    saw_entity = true;
                    break;
                case CYD_ROW_TIMER:
                    saw_timer = true;
                    break;
                case CYD_ROW_CLOCK:
                    saw_clock = true;
                    break;
            }
        }
    }

    // The fixture set exists to exercise every row type; if a rewrite drops one, the gate's coverage
    // quietly shrank. Fail loudly instead.
    CHECK(saw_status);
    CHECK(saw_action);
    CHECK(saw_toggle);
    CHECK(saw_stepper);
    CHECK(saw_divider);
    CHECK(saw_slate);
    CHECK(saw_paper);
    CHECK(saw_contrast);
    CHECK(saw_climate);
    CHECK(saw_multi);
    CHECK(saw_scene);
    CHECK(saw_message);
    CHECK(saw_entity);
    CHECK(saw_timer);
    CHECK(saw_clock);

    TEST_SUMMARY();
}
