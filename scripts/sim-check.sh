#!/bin/sh
# Visual gate: render every simulator fixture and diff it against the committed references.
#   npm run sim:check            compare (CI)
#   npm run sim:check -- --update  rewrite the references from the current renderer
set -eu
cd "$(dirname "$0")/.."
exec node sim/check.mjs "$@"
