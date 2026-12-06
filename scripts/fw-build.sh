#!/bin/sh
# Build the firmware in a container volume, not on a bind mount.
#
# Docker Desktop on macOS truncates files written in parallel to a bind-mounted directory, so the
# source tree is copied into a named volume and only the three flash artifacts are copied back.
set -eu

cd "$(dirname "$0")/.."

VOLUME=cyd4agents-firmware-build
IMAGE=espressif/idf:release-v6.2

docker volume inspect "$VOLUME" >/dev/null 2>&1 || docker volume create "$VOLUME" >/dev/null
rm -f firmware/build/cyd4agents.bin firmware/build/bootloader.bin firmware/build/partition-table.bin
mkdir -p firmware/build

docker run --rm \
  -e IDF_CCACHE_ENABLE=0 \
  -e IDF_CONFIGDEP_ENABLE=0 \
  -e IDF_GIT_SAFE_DIR=/opt/esp/idf \
  -v "$PWD/firmware:/src:ro" \
  -v "$VOLUME:/project" \
  -v "$PWD/firmware/build:/out" \
  -w /project \
  "$IMAGE" \
  bash -lc '
    set -e
    find /project -mindepth 1 -maxdepth 1 \
      ! -name build ! -name managed_components ! -name dependencies.lock \
      -exec rm -rf {} +
    cp -a /src/. /project/
    # sdkconfig is regenerated from sdkconfig.defaults every build; keeping it silently ignores
    # changes to the defaults.
    rm -f /project/sdkconfig /project/sdkconfig.old
    idf.py build
    cp build/cyd4agents.bin build/bootloader/bootloader.bin build/partition_table/partition-table.bin /out/
  '

docker run --rm -v "$PWD/firmware/build:/out" alpine:3 \
  chown -R "$(id -u):$(id -g)" /out >/dev/null

ls -l firmware/build/*.bin
