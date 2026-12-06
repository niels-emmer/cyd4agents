#!/bin/sh
# Render one simulator fixture to a PNG.
#   npm run sim -- sim/fixtures/default.json /tmp/default.png
set -eu
cd "$(dirname "$0")/.."
exec node sim/render.mjs "$@"
