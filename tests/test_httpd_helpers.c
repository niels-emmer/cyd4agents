// httpd_helpers.h + status.h pure logic: constant-time bearer compare (F5) and brightness clamp.
// These are the parts of the F5/F7 fixes that can be proven on the host; the async path (F3) and
// the route gate (F6) need the ESP-IDF server and are verified by code review + the device checks.
#include <string.h>

#include "net/httpd_helpers.h"
#include "status/status.h"
#include "test.h"

int main(void) {
    // Constant-time compare: equal byte-for-byte strings match.
    {
        CHECK(cyd_ct_equal("Bearer abc", 10, "Bearer abc", 10));
        CHECK(cyd_ct_equal("", 0, "", 0));
        CHECK(cyd_ct_equal("x", 1, "x", 1));
    }

    // A difference anywhere — first, middle, last byte — must fail. The compare must not rely on a
    // particular mismatch position (that is the timing property; here we assert correctness).
    {
        CHECK(!cyd_ct_equal("Bearer abc", 10, "bearer abc", 10)); // first byte
        CHECK(!cyd_ct_equal("Bearer abc", 10, "Bearer zbc", 10)); // middle
        CHECK(!cyd_ct_equal("Bearer abc", 10, "Bearer abd", 10)); // last
    }

    // Length mismatches fail even when one string is a prefix of the other (no length-extension
    // surprise, and no out-of-bounds read past the shorter buffer).
    {
        CHECK(!cyd_ct_equal("Bearer abc", 10, "Bearer abcd", 11));
        CHECK(!cyd_ct_equal("Bearer abcd", 11, "Bearer abc", 10));
        CHECK(!cyd_ct_equal("Bearer ", 7, "", 0));
    }

    // NULL is never authorised.
    {
        CHECK(!cyd_ct_equal(NULL, 0, "", 0));
        CHECK(!cyd_ct_equal("", 0, NULL, 0));
        CHECK(!cyd_ct_equal(NULL, 0, NULL, 0));
    }

    // Brightness clamp: out-of-range values saturate, in-range pass through unchanged.
    {
        CHECK_EQ_INT(cyd_status_clamp_percent(-100), 0);
        CHECK_EQ_INT(cyd_status_clamp_percent(-1), 0);
        CHECK_EQ_INT(cyd_status_clamp_percent(0), 0);
        CHECK_EQ_INT(cyd_status_clamp_percent(37), 37);
        CHECK_EQ_INT(cyd_status_clamp_percent(100), 100);
        CHECK_EQ_INT(cyd_status_clamp_percent(101), 100);
        CHECK_EQ_INT(cyd_status_clamp_percent(9999), 100);
    }

    // MCP envelope recognition (F7): only a tools/call set_brightness with an integer 0..100 counts.
    {
        const char *good =
            "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"tools/call\",\"params\":"
            "{\"name\":\"set_brightness\",\"arguments\":{\"percent\":42}}}";
        long percent = -1;
        CHECK(cyd_mcp_brightness_percent(good, strlen(good), &percent));
        CHECK_EQ_INT(percent, 42);

        const char *zero =
            "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":"
            "{\"name\":\"set_brightness\",\"arguments\":{\"percent\":0}}}";
        CHECK(cyd_mcp_brightness_percent(zero, strlen(zero), &percent));
        CHECK_EQ_INT(percent, 0);

        // Not set_brightness, missing arguments, missing params, or out-of-range are all ignored.
        const char *other =
            "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":"
            "{\"name\":\"screen_get\",\"arguments\":{\"percent\":42}}}";
        CHECK(!cyd_mcp_brightness_percent(other, strlen(other), &percent));

        const char *no_args =
            "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":"
            "{\"name\":\"set_brightness\"}}";
        CHECK(!cyd_mcp_brightness_percent(no_args, strlen(no_args), &percent));

        const char *over =
            "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":"
            "{\"name\":\"set_brightness\",\"arguments\":{\"percent\":101}}}";
        CHECK(!cyd_mcp_brightness_percent(over, strlen(over), &percent));

        const char *as_string =
            "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"tools/call\",\"params\":"
            "{\"name\":\"set_brightness\",\"arguments\":{\"percent\":\"42\"}}}";
        CHECK(!cyd_mcp_brightness_percent(as_string, strlen(as_string), &percent));

        const char *rest_body = "{\"percent\":42}";
        CHECK(!cyd_mcp_brightness_percent(rest_body, strlen(rest_body), &percent));
    }

    // Single-waiter gate (F-3): exactly one blocking wait may hold the slot; a second take fails
    // until the first waiter releases it. The real concurrency is device-only, but the claim/release
    // state machine the HTTP handlers use is pure and is checked here.
    {
        volatile int slot = 0;
        CHECK(cyd_wait_slot_take(&slot));
        CHECK(!cyd_wait_slot_take(&slot));
        CHECK(!cyd_wait_slot_take(&slot));
        cyd_wait_slot_release(&slot);
        CHECK(cyd_wait_slot_take(&slot));
        cyd_wait_slot_release(&slot);
        CHECK(cyd_wait_slot_take(&slot));
        cyd_wait_slot_release(&slot);
    }

    TEST_SUMMARY();
}
