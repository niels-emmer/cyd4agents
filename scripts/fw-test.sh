#!/bin/sh
# Host tests for the firmware's pure modules (JSON cursor, screen model, event ring, args).
# No ESP-IDF and no hardware: these are the parts where a bug is invisible in a diff and expensive
# on the device. ESP-IDF/FreeRTOS calls are supplied by tests/stubs/.
set -eu

cd "$(dirname "$0")/.."

CC=${CC:-clang}
# -Wno-unused-function: model.c carries one dead static helper (patch_value). It is harmless and
# reported in docs/AUDIT.md rather than edited just to silence the host build.
CFLAGS="-std=c11 -Wall -Wextra -Werror -Wno-unused-parameter -Wno-unused-function \
  -I firmware/main -I firmware/main/include -I tests -I tests/stubs"

OUT="${TMPDIR:-/tmp}/cyd4agents-host-test.$$"
mkdir -p "$OUT"
trap 'rm -rf "$OUT"' EXIT INT TERM

echo "building host tests into $OUT"

$CC $CFLAGS tests/test_json.c firmware/main/json.c -o "$OUT/test_json"
$CC $CFLAGS tests/test_args.c firmware/main/json.c firmware/main/args.c -o "$OUT/test_args"
$CC $CFLAGS tests/test_model.c firmware/main/json.c firmware/main/model/model_json.c \
  firmware/main/model/model.c tests/stubs/stubs.c -pthread -o "$OUT/test_model"
$CC $CFLAGS tests/test_events.c firmware/main/events/events.c \
  firmware/main/model/model.c firmware/main/model/model_json.c firmware/main/json.c \
  tests/stubs/stubs.c -pthread -o "$OUT/test_events"
$CC $CFLAGS tests/test_ha.c firmware/main/net/ha.c \
  firmware/main/model/model.c firmware/main/model/model_json.c firmware/main/json.c \
  tests/stubs/stubs.c -pthread -o "$OUT/test_ha"

status=0
for test in test_json test_args test_model test_events test_ha; do
  echo "--- $test ---"
  "$OUT/$test" || status=1
done

if [ "$status" -ne 0 ]; then
  echo "HOST TESTS FAILED" >&2
fi
exit "$status"
