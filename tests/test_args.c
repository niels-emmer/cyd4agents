// args.c: the top-level lookup helpers MCP/REST use to read tool arguments. Bounded and
// type-strict; a wrong-type lookup must fail rather than coerce.
#include <string.h>

#include "args.h"
#include "test.h"

static const char *ARGS =
    "{\"name\":\"screen_set\",\"count\":42,\"on\":true,\"ratio\":1.5,"
    "\"nested\":{\"count\":999},\"text\":\"hi\"}";

int main(void) {
    const size_t len = strlen(ARGS);

    // String, int, bool and number lookups.
    {
        char out[32];
        CHECK(args_string(ARGS, len, "name", out, sizeof(out)));
        CHECK_STR(out, "screen_set");
        CHECK(args_string(ARGS, len, "text", out, sizeof(out)));
        CHECK_STR(out, "hi");
    }
    {
        long value = 0;
        CHECK(args_int(ARGS, len, "count", &value));
        CHECK_EQ_INT(value, 42);
    }
    {
        bool value = false;
        CHECK(args_bool(ARGS, len, "on", &value));
        CHECK(value);
    }
    {
        double value = 0;
        CHECK(args_number(ARGS, len, "ratio", &value));
        CHECK(value > 1.4999 && value < 1.5001);
    }

    // Missing and nested keys are not top-level.
    {
        char out[16];
        long number = 0;
        bool flag = false;
        CHECK(!args_string(ARGS, len, "missing", out, sizeof(out)));
        CHECK(!args_int(ARGS, len, "nested", &number));
        CHECK(!args_int(ARGS, len, "missing", &number));
        CHECK(!args_bool(ARGS, len, "missing", &flag));
    }

    // Wrong type fails rather than converts.
    {
        long number = 0;
        CHECK(!args_int(ARGS, len, "name", &number));
        char out[16];
        CHECK(!args_string(ARGS, len, "count", out, sizeof(out)));
    }

    // args_find returns the raw span of a value.
    {
        const char *start = NULL;
        size_t span = 0;
        CHECK(args_find(ARGS, len, "nested", &start, &span));
        CHECK_EQ_INT(span, 13); // {"count":999}
        CHECK(args_find(ARGS, len, "on", &start, &span));
        CHECK_EQ_INT(span, 4); // true
    }

    // Malformed and non-object bodies are refused, not guessed at.
    {
        char out[16];
        long number = 0;
        CHECK(!args_string("not json", 8, "name", out, sizeof(out)));
        CHECK(!args_int("[1,2,3]", 7, "0", &number));
        CHECK(!args_int("", 0, "name", &number));
        CHECK(!args_int("{\"a\":", 5, "a", &number)); // key present, value missing
    }

    TEST_SUMMARY();
}
