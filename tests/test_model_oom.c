// model.c allocation-failure mapping (H3): the write path's ~5.8 KB scratch copy is a checked heap
// block now. Compiled with -DCYD_MODEL_TEST_ALLOC_FAIL, the allocator always returns NULL, so this
// exercises the real branch: screen_set / screen_edit must return ESP_ERR_NO_MEM, name the reason,
// and leave the live screen and its rev exactly as they were.
#include <stdio.h>
#include <string.h>

#include "esp_err.h"
#include "model.h"
#include "test.h"

static const char *DOC =
    "{\"title\":\"Home\",\"rows\":["
    "{\"id\":\"living\",\"type\":\"status\",\"label\":\"Living\",\"value\":\"21.5\",\"unit\":\"C\"}"
    "]}";

int main(void) {
    char err[160];

    cyd_model_init();

    // Seed the live screen through the C-structure setter, which does not allocate.
    cyd_screen_t seed;
    memset(&seed, 0, sizeof(seed));
    snprintf(seed.title, sizeof(seed.title), "Seed");
    seed.row_count = 1;
    seed.rows[0].type = CYD_ROW_STATUS;
    snprintf(seed.rows[0].id, sizeof(seed.rows[0].id), "seed");
    snprintf(seed.rows[0].label, sizeof(seed.rows[0].label), "Seed");
    snprintf(seed.rows[0].value, sizeof(seed.rows[0].value), "1");
    cyd_model_set(&seed);

    const uint32_t rev_before = cyd_model_rev();
    const uint32_t gen_before = cyd_model_struct_gen();
    cyd_screen_t before;
    cyd_model_snapshot(&before);

    // screen_set: no scratch block, so no parse, no mutation, a named error.
    err[0] = '\0';
    CHECK_EQ_INT(cyd_model_set_json(DOC, strlen(DOC), err, sizeof(err)), ESP_ERR_NO_MEM);
    CHECK_STR(err, "insufficient memory (screen copy)");
    CHECK_EQ_INT(cyd_model_rev(), rev_before);
    CHECK_EQ_INT(cyd_model_struct_gen(), gen_before);
    cyd_screen_t after_set;
    cyd_model_snapshot(&after_set);
    CHECK_EQ_INT(memcmp(&before, &after_set, sizeof(before)), 0);

    // screen_edit: the same guarantee, with the edit document rejected whole.
    err[0] = '\0';
    const char *edit = "{\"title\":\"Other\"}";
    CHECK_EQ_INT(cyd_model_edit_json(edit, strlen(edit), err, sizeof(err)), ESP_ERR_NO_MEM);
    CHECK_STR(err, "insufficient memory (screen copy)");
    CHECK_EQ_INT(cyd_model_rev(), rev_before);
    CHECK_EQ_INT(cyd_model_struct_gen(), gen_before);
    cyd_screen_t after_edit;
    cyd_model_snapshot(&after_edit);
    CHECK_EQ_INT(memcmp(&before, &after_edit, sizeof(before)), 0);

    // The lock is released on the failure path: a subsequent read still works.
    CHECK_EQ_INT(cyd_model_rev(), rev_before);

    TEST_SUMMARY();
}
