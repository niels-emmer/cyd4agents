// json.c: the bounded cursor every screen/MCP/HA read goes through. A parsing bug here corrupts
// state silently, so the malformed and boundary cases are the point.
#include <string.h>

#include "json.h"
#include "test.h"

static cyd_json_t open(const char *text) {
    cyd_json_t json;
    cyd_json_init(&json, text, strlen(text));
    return json;
}

int main(void) {
    // Whitespace and single-character eats.
    {
        cyd_json_t json = open("  \n\t{ ");
        CHECK_EQ_INT(cyd_json_peek(&json), '{');
        CHECK(cyd_json_eat(&json, '{'));
        CHECK(!cyd_json_eat(&json, '{'));
        CHECK_EQ_INT(cyd_json_peek(&json), '\0');
    }

    // Strings, escapes, and truncation at the output cap.
    {
        cyd_json_t json = open("\"hello\"");
        char out[16];
        CHECK(cyd_json_string(&json, out, sizeof(out)));
        CHECK_STR(out, "hello");
    }
    {
        cyd_json_t json = open("\"a\\n\\t\\\"\\\\/b\"");
        char out[32];
        CHECK(cyd_json_string(&json, out, sizeof(out)));
        CHECK_STR(out, "a\n\t\"\\/b");
    }
    {
        // \u0041 is ASCII 'A'; an escape above 0x7F is UTF-8, not '?'. The baked Montserrat fonts
        // carry U+00B0 (degree), so °C survives a JSON-escaped screen document.
        cyd_json_t json = open("\"\\u0041\\u00e9\"");
        char out[16];
        CHECK(cyd_json_string(&json, out, sizeof(out)));
        CHECK_STR(out, "A\xC3\xA9");
    }
    {
        // ° -> C2 B0 and • -> E2 80 A2 (2- and 3-byte sequences).
        cyd_json_t json = open("\"21.5 \\u00b0C\"");
        char out[32];
        CHECK(cyd_json_string(&json, out, sizeof(out)));
        CHECK_STR(out, "21.5 \xC2\xB0" "C");
        CHECK_EQ_INT(strlen(out), 8);
        json = open("\"\\u2022 item\"");
        CHECK(cyd_json_string(&json, out, sizeof(out)));
        CHECK_STR(out, "\xE2\x80\xA2 item");
        // Uppercase hex digits are the same escape.
        json = open("\"\\u00B0\"");
        CHECK(cyd_json_string(&json, out, sizeof(out)));
        CHECK_STR(out, "\xC2\xB0");
    }
    {
        // A surrogate pair is one 4-byte code point (U+1F600: F0 9F 98 80); each half alone fails.
        cyd_json_t json = open("\"\\ud83d\\ude00\"");
        char out[16];
        CHECK(cyd_json_string(&json, out, sizeof(out)));
        CHECK_STR(out, "\xF0\x9F\x98\x80");
        CHECK_EQ_INT(strlen(out), 4);
        json = open("\"\\ud83d\"");
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
        json = open("\"\\ude00\"");
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
        json = open("\"\\ud83dX\"");
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
        json = open("\"\\ud83d\\u0041\"");
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
    }
    {
        // Malformed and truncated hex is rejected, not guessed.
        char out[16];
        cyd_json_t json = open("\"\\u00\"");
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
        json = open("\"\\u00g0\"");
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
        json = open("\"\\u0");
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
        json = open("\"\\u");
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
    }
    {
        // The output cap holds: a code point that does not fit whole is dropped, never half-written,
        // so the result stays valid UTF-8 and stays NUL-terminated.
        cyd_json_t json = open("\"a\\u00b0b\"");
        char out[3]; // 'a' + degree(2) + NUL would need 4: the degree is dropped, 'b' still lands
        CHECK(cyd_json_string(&json, out, sizeof(out)));
        CHECK_STR(out, "ab");
        char tight[3]; // exactly 2 bytes + NUL
        json = open("\"\\u00b0\"");
        CHECK(cyd_json_string(&json, tight, sizeof(tight)));
        CHECK_STR(tight, "\xC2\xB0");
        char too_small[2];
        json = open("\"\\u00b0\"");
        CHECK(cyd_json_string(&json, too_small, sizeof(too_small)));
        CHECK_STR(too_small, "");
        // A 4-byte code point needs 5 bytes with the NUL; 4 is one short, so it is dropped whole.
        char pair_cap4[4];
        json = open("\"\\ud83d\\ude00\"");
        CHECK(cyd_json_string(&json, pair_cap4, sizeof(pair_cap4)));
        CHECK_STR(pair_cap4, "");
        char pair_cap5[5];
        json = open("\"\\ud83d\\ude00\"");
        CHECK(cyd_json_string(&json, pair_cap5, sizeof(pair_cap5)));
        CHECK_STR(pair_cap5, "\xF0\x9F\x98\x80");
    }
    {
        // Raw UTF-8 passthrough still works, mixed with escapes.
        cyd_json_t json = open("\"21.5 \xC2\xB0" "C \\u2022 ok\"");
        char out[32];
        CHECK(cyd_json_string(&json, out, sizeof(out)));
        CHECK_STR(out, "21.5 \xC2\xB0" "C \xE2\x80\xA2 ok");
    }
    {
        cyd_json_t json = open("\"abcdef\"");
        char out[3];
        CHECK(cyd_json_string(&json, out, sizeof(out)));
        CHECK_STR(out, "ab");
    }
    {
        // An unescaped control character is invalid JSON.
        cyd_json_t json = open("\"a\x01b\"");
        char out[16];
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
    }
    {
        // Unterminated string.
        cyd_json_t json = open("\"never ends");
        char out[16];
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
    }
    {
        // A truncated buffer must fail, not read past the end.
        cyd_json_t json;
        cyd_json_init(&json, "\"hello world\"", 5);
        char out[16];
        CHECK(!cyd_json_string(&json, out, sizeof(out)));
    }

    // Integers: sign, saturation, and rejection of fractions/exponents.
    {
        cyd_json_t json = open("42");
        long value = 0;
        CHECK(cyd_json_int(&json, &value));
        CHECK_EQ_INT(value, 42);
    }
    {
        cyd_json_t json = open("-7");
        long value = 0;
        CHECK(cyd_json_int(&json, &value));
        CHECK_EQ_INT(value, -7);
    }
    {
        cyd_json_t json = open("999999999999999");
        long value = 0;
        CHECK(cyd_json_int(&json, &value));
        CHECK_EQ_INT(value, 2147483647L);
    }
    {
        cyd_json_t json = open("1.5");
        long value = 0;
        CHECK(!cyd_json_int(&json, &value));
    }
    {
        cyd_json_t json = open("1e3");
        long value = 0;
        CHECK(!cyd_json_int(&json, &value));
    }
    {
        cyd_json_t json = open("abc");
        long value = 0;
        CHECK(!cyd_json_int(&json, &value));
    }

    // Numbers: fraction, sign, exponent rejection.
    {
        cyd_json_t json = open("1.5");
        double value = 0;
        CHECK(cyd_json_number(&json, &value));
        CHECK(value > 1.4999 && value < 1.5001);
    }
    {
        cyd_json_t json = open("-0.25");
        double value = 0;
        CHECK(cyd_json_number(&json, &value));
        CHECK(value < -0.2499 && value > -0.2501);
    }
    {
        cyd_json_t json = open("1e3");
        double value = 0;
        CHECK(!cyd_json_number(&json, &value));
    }

    // Booleans and null skip.
    {
        cyd_json_t json = open("true");
        bool value = false;
        CHECK(cyd_json_bool(&json, &value));
        CHECK(value);
        json = open("false");
        value = true;
        CHECK(cyd_json_bool(&json, &value));
        CHECK(!value);
        json = open("tru");
        CHECK(!cyd_json_bool(&json, &value));
    }

    // skip() walks any nested value whole.
    {
        cyd_json_t json = open("{\"a\":[1,true,null,{\"b\":\"x\"}]}");
        CHECK(cyd_json_skip(&json));
        CHECK_EQ_INT(cyd_json_peek(&json), '\0');
    }
    {
        cyd_json_t json = open("[1,2");
        CHECK(!cyd_json_skip(&json));
    }

    // member() reads the name and the colon; raw() captures exactly one value span.
    {
        cyd_json_t json = open("{\"screen\":{\"title\":\"Home\"}}");
        CHECK(cyd_json_eat(&json, '{'));
        char name[16];
        CHECK(cyd_json_member(&json, name, sizeof(name)));
        CHECK_STR(name, "screen");
        const char *start = NULL;
        size_t span = 0;
        CHECK(cyd_json_raw(&json, &start, &span));
        CHECK_EQ_INT(span, 16); // {"title":"Home"}
        CHECK(cyd_json_eat(&json, '}'));
    }

    // An object member without a colon is rejected.
    {
        cyd_json_t json = open("{\"a\" 1}");
        CHECK(cyd_json_eat(&json, '{'));
        char name[8];
        CHECK(!cyd_json_member(&json, name, sizeof(name)));
    }

    TEST_SUMMARY();
}
