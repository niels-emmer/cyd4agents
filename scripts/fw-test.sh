#!/bin/sh
# Host tests for the firmware's pure modules (JSON cursor, screen model, event ring, args).
# No ESP-IDF and no hardware: these are the parts where a bug is invisible in a diff and expensive
# on the device. ESP-IDF/FreeRTOS calls are supplied by tests/stubs/.
set -eu

cd "$(dirname "$0")/.."

CC=${CC:-clang}
CFLAGS="-std=c11 -Wall -Wextra -Werror -Wno-unused-parameter \
  -I firmware/main -I firmware/main/include -I tests -I tests/stubs"

OUT="${TMPDIR:-/tmp}/cyd4agents-host-test.$$"
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT INT TERM

echo "building host tests into $OUT"

$CC $CFLAGS tests/test_json.c firmware/main/json.c -o "$OUT/test_json"
$CC $CFLAGS tests/test_args.c firmware/main/json.c firmware/main/args.c -o "$OUT/test_args"
$CC $CFLAGS tests/test_model.c firmware/main/json.c firmware/main/model/model_json.c \
  firmware/main/model/model.c firmware/main/model/entity.c tests/stubs/stubs.c -pthread \
  -o "$OUT/test_model"
# H3: compile model.c with the scratch allocator forced to NULL and assert screen_set/screen_edit
# fail cleanly (ESP_ERR_NO_MEM) without touching the live screen.
$CC $CFLAGS -DCYD_MODEL_TEST_ALLOC_FAIL tests/test_model_oom.c firmware/main/json.c \
  firmware/main/model/model_json.c firmware/main/model/model.c firmware/main/model/entity.c \
  tests/stubs/stubs.c -pthread -o "$OUT/test_model_oom"
$CC $CFLAGS tests/test_theme.c firmware/main/json.c firmware/main/model/model_json.c \
  firmware/main/model/model.c firmware/main/model/entity.c tests/stubs/stubs.c -pthread \
  -o "$OUT/test_theme"
# Action rows: the ha_event kind (parse/validate/write, charset and field rules).
$CC $CFLAGS tests/test_action.c firmware/main/json.c firmware/main/model/model_json.c \
  firmware/main/model/model.c firmware/main/model/entity.c tests/stubs/stubs.c -pthread \
  -o "$OUT/test_action"
$CC $CFLAGS tests/test_events.c firmware/main/events/events.c firmware/main/events/event_log.c \
  firmware/main/model/model.c firmware/main/model/model_json.c firmware/main/model/entity.c \
  firmware/main/json.c tests/stubs/stubs.c -pthread -o "$OUT/test_events"
$CC $CFLAGS tests/test_store.c -o "$OUT/test_store"
# Display policy: HH:MM, local time with a fixed offset, quiet windows, theme override, brightness.
$CC $CFLAGS tests/test_display_policy.c -o "$OUT/test_display_policy"
# Clock row: parse/validate/write, showDate default/round-trip, equality.
$CC $CFLAGS tests/test_clock.c firmware/main/json.c firmware/main/model/model_json.c \
  firmware/main/model/model.c firmware/main/model/entity.c tests/stubs/stubs.c -pthread \
  -o "$OUT/test_clock"
# Timer row: parse/validate/write and the Start/Pause/Reset/completion state machine.
$CC $CFLAGS tests/test_timer.c firmware/main/json.c firmware/main/model/model_json.c \
  firmware/main/model/model.c firmware/main/model/entity.c tests/stubs/stubs.c -pthread \
  -o "$OUT/test_timer"
$CC $CFLAGS tests/test_mcp.c firmware/main/net/mcp.c firmware/main/args.c firmware/main/json.c \
  -o "$OUT/test_mcp"
$CC $CFLAGS -DCYD_HA_HOST_TEST tests/test_ha.c firmware/main/net/ha.c \
  firmware/main/model/model.c firmware/main/model/model_json.c firmware/main/model/entity.c \
  firmware/main/json.c tests/stubs/stubs.c -pthread -o "$OUT/test_ha"
$CC $CFLAGS -DCYD_HA_HOST_TEST -I tests/api_stubs tests/test_api_device.c firmware/main/api.c \
  firmware/main/net/ha.c firmware/main/model/model.c firmware/main/model/model_json.c \
  firmware/main/model/entity.c firmware/main/json.c firmware/main/args.c tests/stubs/stubs.c \
  -pthread -o "$OUT/test_api_device"
$CC $CFLAGS sim/test_fixtures.c firmware/main/json.c firmware/main/model/model_json.c \
  firmware/main/model/model.c firmware/main/model/entity.c tests/stubs/stubs.c -pthread \
  -o "$OUT/test_sim_fixtures"

status=0
for test in test_json test_args test_model test_model_oom test_theme test_action test_events \
  test_store test_timer test_display_policy test_clock test_mcp test_ha test_api_device \
  test_sim_fixtures; do
  echo "--- $test ---"
  "$OUT/$test" || status=1
done

# F5 constant-time compare + F7 brightness clamp / MCP envelope helpers (needs args.c + json.c).
$CC $CFLAGS tests/test_httpd_helpers.c firmware/main/args.c firmware/main/json.c -o "$OUT/test_httpd_helpers"
echo "--- test_httpd_helpers ---"
"$OUT/test_httpd_helpers" || status=1

# RGB LED mapping, heap-guard thresholds and WiFi backoff (pure status.h / wifi.h helpers).
$CC $CFLAGS tests/test_status_wifi.c -o "$OUT/test_status_wifi"
echo "--- test_status_wifi ---"
"$OUT/test_status_wifi" || status=1

# Pure UI layout/value rules (thermostat clamp, modal geometry, scene slots, message lines).
$CC $CFLAGS tests/test_ui_logic.c -o "$OUT/test_ui_logic"
echo "--- test_ui_logic ---"
"$OUT/test_ui_logic" || status=1

# Generic HA entity rows: domain whitelist, sheet action -> fixed service table, tone and bodies.
$CC $CFLAGS tests/test_entity.c firmware/main/model/entity.c -o "$OUT/test_entity"
echo "--- test_entity ---"
"$OUT/test_entity" || status=1

# The `CYDPROV <json>` browser-setup line: field limits, spaces in SSID/passphrase, oversize refusal.
$CC $CFLAGS tests/test_provision.c firmware/main/net/provision_json.c firmware/main/json.c \
  -o "$OUT/test_provision"
echo "--- test_provision ---"
"$OUT/test_provision" || status=1

if [ "$status" -ne 0 ]; then
  echo "HOST TESTS FAILED" >&2
fi
exit "$status"
