// status.h + wifi.h pure logic: the RGB LED semantic mapping and colour table, the bounded heap
// guard thresholds, and the WiFi exponential backoff. These are the parts of the device-polish work
// that can be proven on the host; the timer/event wiring and the LEDC/esp_wifi drivers need the
// device.
#include <stdint.h>

#include "net/wifi.h"
#include "status/status.h"
#include "test.h"

int main(void) {
    // --- LED semantic precedence ---------------------------------------------------------------
    {
        // An error dominates everything, including a prompt and an agent flash.
        CHECK_EQ_INT(cyd_status_resolve(true, false, false, true, true, false), CYD_LED_ERROR);
        // HA configured but down is an error even with no other fault.
        CHECK_EQ_INT(cyd_status_resolve(false, true, false, false, false, false), CYD_LED_ERROR);
        // HA unconfigured is NOT an error: the device is useful without HA.
        CHECK_EQ_INT(cyd_status_resolve(false, false, false, false, false, false), CYD_LED_IDLE);
        // WiFi reconnecting is an error/offline state.
        CHECK_EQ_INT(cyd_status_resolve(false, false, false, false, false, true), CYD_LED_ERROR);
        // A pending unanswered prompt is amber, but only after error/HA/WiFi are clear.
        CHECK_EQ_INT(cyd_status_resolve(false, true, true, true, false, false), CYD_LED_PROMPT);
        CHECK_EQ_INT(cyd_status_resolve(false, false, false, true, true, false), CYD_LED_PROMPT);
        // An agent flash shows blue when idle (no prompt, no error).
        CHECK_EQ_INT(cyd_status_resolve(false, false, false, false, true, false), CYD_LED_AGENT);
        CHECK_EQ_INT(cyd_status_resolve(false, true, true, false, true, false), CYD_LED_AGENT);
        // Green requires no fault, no prompt and no flash.
        CHECK_EQ_INT(cyd_status_resolve(false, true, true, false, false, false), CYD_LED_IDLE);
    }

    // --- Colour table --------------------------------------------------------------------------
    {
        const cyd_rgb_t green = cyd_status_rgb_for(CYD_LED_IDLE);
        const cyd_rgb_t amber = cyd_status_rgb_for(CYD_LED_PROMPT);
        const cyd_rgb_t red = cyd_status_rgb_for(CYD_LED_ERROR);
        const cyd_rgb_t blue = cyd_status_rgb_for(CYD_LED_AGENT);

        // Each colour is dominated by its name: green, amber (red+green), red, blue.
        CHECK(green.g > green.r && green.g > green.b);
        CHECK(amber.r > 0 && amber.g > 0 && amber.b == 0);
        CHECK(red.r > red.g && red.r > red.b);
        CHECK(blue.b > blue.r && blue.b > blue.g);

        // The four states are visibly distinct.
        CHECK(!(green.r == red.r && green.g == red.g && green.b == red.b));
        CHECK(!(amber.r == red.r && amber.g == red.g && amber.b == red.b));
        CHECK(!(blue.r == green.r && blue.g == green.g && blue.b == green.b));

        // Whatever the default maps to is green.
        CHECK_EQ_INT(cyd_status_rgb_for((cyd_led_semantic_t)99).g, green.g);
    }

    // --- Heap guard thresholds -----------------------------------------------------------------
    {
        const size_t free_floor = CYD_HEAP_GUARD_MIN_FREE_BYTES;
        const size_t block_floor = CYD_HEAP_GUARD_MIN_BLOCK_BYTES;

        // At or above both floors: OK.
        CHECK_EQ_INT(cyd_heap_level(free_floor, block_floor), CYD_HEAP_OK);
        CHECK_EQ_INT(cyd_heap_level(80u * 1024u, 57u * 1024u), CYD_HEAP_OK);
        CHECK(cyd_heap_guard_ok(free_floor, block_floor));

        // Below either floor but not below half: LOW (degrade, do not panic).
        CHECK_EQ_INT(cyd_heap_level(free_floor - 1u, block_floor), CYD_HEAP_LOW);
        CHECK_EQ_INT(cyd_heap_level(free_floor, block_floor - 1u), CYD_HEAP_LOW);
        CHECK(!cyd_heap_guard_ok(free_floor - 1u, block_floor));

        // Below half of either floor: CRITICAL (refuse allocations).
        CHECK_EQ_INT(cyd_heap_level(free_floor / 2u - 1u, block_floor), CYD_HEAP_CRITICAL);
        CHECK_EQ_INT(cyd_heap_level(free_floor, block_floor / 2u - 1u), CYD_HEAP_CRITICAL);
        CHECK_EQ_INT(cyd_heap_level(0, 0), CYD_HEAP_CRITICAL);
        CHECK(!cyd_heap_guard_ok(0, 0));

        // A fragmented heap with plenty of total free bytes is still LOW when the largest block is
        // too small to hold one 4 KB tool result.
        CHECK_EQ_INT(cyd_heap_level(80u * 1024u, 4u * 1024u), CYD_HEAP_LOW);
        // The floor itself is above the largest transient allocation, and a 16 KB block is now OK.
        CHECK(block_floor > 4096u);
        CHECK_EQ_INT(cyd_heap_level(80u * 1024u, 16u * 1024u), CYD_HEAP_OK);
    }

    // --- WiFi exponential backoff --------------------------------------------------------------
    {
        CHECK_EQ_INT(cyd_wifi_next_backoff_ms(0), 2000);
        CHECK_EQ_INT(cyd_wifi_next_backoff_ms(1), 2000);
        CHECK_EQ_INT(cyd_wifi_next_backoff_ms(2000), 4000);
        CHECK_EQ_INT(cyd_wifi_next_backoff_ms(4000), 8000);
        CHECK_EQ_INT(cyd_wifi_next_backoff_ms(8000), 16000);
        CHECK_EQ_INT(cyd_wifi_next_backoff_ms(16000), 30000); // 32 s capped to 30 s
        CHECK_EQ_INT(cyd_wifi_next_backoff_ms(30000), 30000);
        CHECK_EQ_INT(cyd_wifi_next_backoff_ms(60000), 30000);
        CHECK_EQ_INT(cyd_wifi_next_backoff_ms(0x80000000u), 30000); // no overflow past the cap

        // The macro values and the function agree.
        CHECK_EQ_INT(CYD_WIFI_BACKOFF_MIN_MS, 2000);
        CHECK_EQ_INT(CYD_WIFI_BACKOFF_MAX_MS, 30000);
    }

    // --- Boot order: no socket before lwIP ------------------------------------------------------
    {
        // The rule the unprovisioned reset loop broke: the HTTP server may only open its listening
        // socket once the TCP/IP stack exists. Without it, httpd_start() opened one anyway and
        // asserted in lwIP (tcpip_send_msg_wait_sem, "invalid mbox").
        CHECK(!cyd_boot_net_ok(false, true));
        CHECK(cyd_boot_net_ok(true, true));
        // Nothing to open, no stack needed: booting without the server is not an error.
        CHECK(cyd_boot_net_ok(false, false));
        CHECK(cyd_boot_net_ok(true, false));
        // The server always wants a socket, so the guard must refuse exactly the broken pairing.
        CHECK(!cyd_boot_net_ok(false, true));
    }

    TEST_SUMMARY();
}
