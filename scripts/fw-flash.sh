#!/bin/sh
# Flash a built firmware from the host. Docker cannot see /dev/cu.* on macOS.
#
# Usage: sh scripts/fw-flash.sh [/dev/cu.usbserial-XXXX]
set -eu

cd "$(dirname "$0")/.."
BUILD=firmware/build

if [ ! -f "$BUILD/cyd4agents.bin" ]; then
  echo "no $BUILD/cyd4agents.bin - run 'npm run fw:build' first" >&2
  exit 1
fi

PORT=${1:-${CYD_SERIAL_PORT:-}}
if [ -z "$PORT" ]; then
  PORT=$(ls /dev/cu.usbserial-* 2>/dev/null | head -1 || true)
fi
if [ -z "$PORT" ]; then
  echo "no /dev/cu.usbserial-* port found; pass one explicitly" >&2
  exit 2
fi

echo "flashing $PORT"
# Offsets follow partitions.csv: bootloader 0x1000, partition table 0x8000, factory app 0x10000.
exec esptool.py --chip esp32 -p "$PORT" -b 460800 \
  --before default-reset --after hard-reset \
  write-flash --flash-mode dio --flash-freq 40m --flash-size 4MB \
  0x1000 "$BUILD/bootloader.bin" \
  0x8000 "$BUILD/partition-table.bin" \
  0x10000 "$BUILD/cyd4agents.bin"
