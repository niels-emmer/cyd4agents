#!/bin/sh
# Build the host simulator with clang. No cmake, no SDL, no ESP-IDF.
#
# LVGL is compiled from the same pinned tag the firmware uses (9.6.0) with the same colour depth and
# the same three fonts, because a rendering that differs from the device's is worse than none.
# Objects are cached in sim/build (gitignored), so only edited files recompile.
set -eu

cd "$(dirname "$0")/.."
SIM=sim
BUILD=$SIM/build
LVGL_VERSION=9.6.0   # the tag firmware/main/idf_component.yml pins
CC=${CC:-clang}

# Prefer the copy the firmware build already fetched (same tree, no download). CI has no ESP-IDF, so
# fetch the pinned tag instead: the simulator must not need the device toolchain to exist.
LVGL=firmware/managed_components/lvgl__lvgl
if [ ! -d "$LVGL/src" ]; then
  LVGL=$BUILD/vendor/lvgl-$LVGL_VERSION
  if [ ! -d "$LVGL/src" ]; then
    echo "fetching lvgl $LVGL_VERSION for the simulator"
    mkdir -p "$BUILD/vendor"
    curl -fsSL "https://github.com/lvgl/lvgl/archive/refs/tags/v$LVGL_VERSION.tar.gz" \
      | tar -xz -C "$BUILD/vendor"
  fi
fi

mkdir -p "$BUILD/obj" "$BUILD/lvgl-obj"

CFLAGS="-std=c11 -O1 -g -Wall -Wno-unused-parameter -Wno-unused-function \
  -Wno-deprecated-declarations -DCYD_SIM_HAS_UI -DCYD_UI_REDUCED_MOTION=1 \
  -I $SIM -I $SIM/shims -I tests/stubs \
  -I firmware/main -I firmware/main/include \
  -I $LVGL \
  -DLV_CONF_INCLUDE_SIMPLE=1"

# lv_conf.h selects which fonts exist, so a change there invalidates every object (the cache does
# not track headers). Without this an added LV_FONT_MONTSERRAT_* links the new font as undefined.
compile() {
  src=$1
  obj=$2
  if [ ! -f "$obj" ] || [ "$src" -nt "$obj" ] || [ "$SIM/lv_conf.h" -nt "$obj" ]; then
    $CC $CFLAGS -c "$src" -o "$obj"
  fi
}

# LVGL itself: every source file, compiled once and cached. Slow the first time (~1 min).
for src in $(find "$LVGL/src" -name '*.c' | sort); do
  obj="$BUILD/lvgl-obj/$(echo "$src" | tr '/' '_' | sed 's/\.c$/.o/')"
  compile "$src" "$obj"
done

# The firmware modules the simulator shares with the device — the device's own code, not copies.
MODULE_OBJS=""
for src in firmware/main/ui/ui.c \
           firmware/main/model/model.c \
           firmware/main/model/model_json.c \
           firmware/main/model/entity.c \
           firmware/main/json.c \
           firmware/main/events/events.c \
           firmware/main/events/event_log.c; do
  obj="$BUILD/obj/$(echo "$src" | tr '/' '_' | sed 's/\.c$/.o/')"
  compile "$src" "$obj"
  MODULE_OBJS="$MODULE_OBJS $obj"
done

# Simulator entry point, the esp_lvgl_port lock stub, and the reusable FreeRTOS/time test doubles.
for src in "$SIM/main.c" "$SIM/stub.c" tests/stubs/stubs.c; do
  obj="$BUILD/obj/$(echo "$src" | tr '/' '_' | sed 's/\.c$/.o/')"
  compile "$src" "$obj"
  MODULE_OBJS="$MODULE_OBJS $obj"
done

$CC $CFLAGS $MODULE_OBJS "$BUILD"/lvgl-obj/*.o -o "$BUILD/cyd-sim" -lm -pthread
echo "$BUILD/cyd-sim"
