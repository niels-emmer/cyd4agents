// M10 theme contract: the optional screen-document field, its persistence through the model, and
// the preset token selection the renderer uses. Pure host code (no LVGL).
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "model.h"
#include "test.h"
#include "ui/theme.h"

static const char *const ROWS = "\"rows\":[{\"id\":\"a\",\"type\":\"status\",\"label\":\"L\",\"value\":\"v\"}]";

static esp_err_t parse(const char *json, cyd_screen_t *out, char *err, size_t err_cap) {
    return cyd_model_parse_json(json, strlen(json), out, err, err_cap);
}

int main(void) {
    char err[128];
    cyd_screen_t screen;

    // Omitted theme defaults to Slate, the boot preset.
    CHECK_EQ_INT(parse("{\"title\":\"T\",\"rows\":[]}", &screen, err, sizeof(err)), ESP_OK);
    CHECK_EQ_INT(screen.theme, CYD_THEME_SLATE);

    // Every documented preset parses to its enum member.
    CHECK_EQ_INT(parse("{\"theme\":\"slate\",\"rows\":[]}", &screen, err, sizeof(err)), ESP_OK);
    CHECK_EQ_INT(screen.theme, CYD_THEME_SLATE);
    CHECK_EQ_INT(parse("{\"theme\":\"paper\",\"rows\":[]}", &screen, err, sizeof(err)), ESP_OK);
    CHECK_EQ_INT(screen.theme, CYD_THEME_PAPER);
    CHECK_EQ_INT(parse("{\"theme\":\"contrast\",\"rows\":[]}", &screen, err, sizeof(err)), ESP_OK);
    CHECK_EQ_INT(screen.theme, CYD_THEME_CONTRAST);

    // An unknown preset is rejected whole, naming the field, rather than silently falling back.
    {
        char doc[256];
        snprintf(doc, sizeof(doc), "{\"theme\":\"neon\",%s}", ROWS);
        CHECK_EQ_INT(parse(doc, &screen, err, sizeof(err)), ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "unknown theme \"neon\"");
    }
    // A non-string theme is rejected too.
    {
        char doc[256];
        snprintf(doc, sizeof(doc), "{\"theme\":7,%s}", ROWS);
        CHECK_EQ_INT(parse(doc, &screen, err, sizeof(err)), ESP_ERR_INVALID_ARG);
        CHECK_CONTAINS(err, "theme must be a string");
    }

    // Name/parse helpers are the one mapping used by both the wire contract and the renderer.
    CHECK_STR(cyd_theme_name(CYD_THEME_SLATE), "slate");
    CHECK_STR(cyd_theme_name(CYD_THEME_PAPER), "paper");
    CHECK_STR(cyd_theme_name(CYD_THEME_CONTRAST), "contrast");
    CHECK_EQ_INT(cyd_theme_parse("paper"), CYD_THEME_PAPER);
    CHECK_EQ_INT(cyd_theme_parse("contrast"), CYD_THEME_CONTRAST);
    CHECK_EQ_INT(cyd_theme_parse("slate"), CYD_THEME_SLATE);
    CHECK_EQ_INT(cyd_theme_parse(NULL), CYD_THEME_SLATE);
    CHECK_EQ_INT(cyd_theme_parse("neon"), CYD_THEME_SLATE);

    // The writer always emits the applied preset, so screen_get round-trips the choice.
    {
        memset(&screen, 0, sizeof(screen));
        screen.theme = CYD_THEME_PAPER;
        snprintf(screen.title, sizeof(screen.title), "P");
        screen.row_count = 1;
        screen.rows[0].type = CYD_ROW_STATUS;
        snprintf(screen.rows[0].id, sizeof(screen.rows[0].id), "a");
        snprintf(screen.rows[0].label, sizeof(screen.rows[0].label), "L");
        snprintf(screen.rows[0].value, sizeof(screen.rows[0].value), "v");
        char json[512];
        CHECK(cyd_model_write_json(&screen, json, sizeof(json)));
        CHECK_CONTAINS(json, "\"theme\":\"paper\"");
        cyd_screen_t again;
        CHECK_EQ_INT(parse(json, &again, err, sizeof(err)), ESP_OK);
        CHECK_EQ_INT(again.theme, CYD_THEME_PAPER);
    }

    // Persistence path: screen_set_json stores the theme; a snapshot exposes it for the UI.
    {
        cyd_model_init();
        CHECK_EQ_INT(cyd_model_set_json("{\"theme\":\"contrast\",\"rows\":[]}",
                                        strlen("{\"theme\":\"contrast\",\"rows\":[]}"), err,
                                        sizeof(err)),
                     ESP_OK);
        cyd_screen_t view;
        cyd_model_snapshot(&view);
        CHECK_EQ_INT(view.theme, CYD_THEME_CONTRAST);
        CHECK_EQ_INT(cyd_model_rev(), 1);
        char json[256];
        CHECK(cyd_model_to_json(json, sizeof(json)));
        CHECK_CONTAINS(json, "\"theme\":\"contrast\"");
    }

    // Token selection: the Slate palette with Contrast's larger type/targets inside its own scale.
    {
        const cyd_ui_tokens_t *slate = cyd_ui_tokens(CYD_THEME_SLATE);
        const cyd_ui_tokens_t *paper = cyd_ui_tokens(CYD_THEME_PAPER);
        const cyd_ui_tokens_t *contrast = cyd_ui_tokens(CYD_THEME_CONTRAST);

        CHECK_EQ_INT(slate->bg, 0x0b0f14);
        CHECK_EQ_INT(slate->surface, 0x141b23);
        CHECK_EQ_INT(slate->accent, 0x22d3ee);
        CHECK_EQ_INT(slate->row_height, 36);
        CHECK_EQ_INT(slate->row_gap, 6);
        CHECK_EQ_INT(slate->strip_height, 22);
        CHECK_EQ_INT(slate->border_width, 1);
        CHECK_EQ_INT(slate->min_target, 32);
        CHECK_EQ_INT(slate->stepper_button, 28);
        CHECK_EQ_INT(slate->value_font_px, 20);
        CHECK_EQ_INT(slate->radius, 12);

        CHECK_EQ_INT(paper->bg, 0xf3f3ee);
        CHECK_EQ_INT(paper->surface, 0xffffff);
        CHECK_EQ_INT(paper->accent, 0x4f46e5);
        CHECK_EQ_INT(paper->ok, 0x16a34a);
        CHECK_EQ_INT(paper->row_height, 36);
        CHECK_EQ_INT(paper->min_target, 32);
        CHECK_EQ_INT(paper->radius, 14);

        CHECK_EQ_INT(contrast->bg, 0x000000);
        CHECK_EQ_INT(contrast->surface, 0x0c0c0c);
        CHECK_EQ_INT(contrast->accent, 0xffd166);
        CHECK_EQ_INT(contrast->row_height, 44);
        CHECK_EQ_INT(contrast->row_gap, 8);
        CHECK_EQ_INT(contrast->strip_height, 24);
        CHECK_EQ_INT(contrast->border_width, 2);
        CHECK_EQ_INT(contrast->min_target, 44);
        CHECK_EQ_INT(contrast->stepper_button, 34);
        CHECK_EQ_INT(contrast->value_font_px, 28);

        // An out-of-range enum selects Slate rather than reading past the table.
        CHECK(cyd_ui_tokens((cyd_theme_t)99) == slate);
    }

    // Tone colours come from the active preset (this is what colours a dot and value text).
    CHECK_EQ_INT(cyd_ui_tone_color(CYD_THEME_SLATE, CYD_TONE_OK), 0x22c55e);
    CHECK_EQ_INT(cyd_ui_tone_color(CYD_THEME_SLATE, CYD_TONE_DEFAULT), 0xe6edf3);
    CHECK_EQ_INT(cyd_ui_tone_color(CYD_THEME_PAPER, CYD_TONE_ERR), 0xdc2626);
    CHECK_EQ_INT(cyd_ui_tone_color(CYD_THEME_CONTRAST, CYD_TONE_WARN), 0xffb020);
    CHECK_EQ_INT(cyd_ui_tone_color(CYD_THEME_CONTRAST, CYD_TONE_MUTED), 0x9ca3af);

    TEST_SUMMARY();
}
