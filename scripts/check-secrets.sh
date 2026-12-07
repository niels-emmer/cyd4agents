#!/bin/sh
# Fast secret scan over tracked files. It is intentionally narrow: token shapes and provisioning
# lines carrying a real value. Placeholders (<ssid>, <ha-token>, <device-token>) never match.
set -eu

cd "$(dirname "$0")/.."

fail=0

scan() {
    pattern=$1
    label=$2
    # Exclude this scanner itself (it contains the patterns), the build tree, .git and the vendored
    # browser flasher bundle (third-party minified code is not a place to look for our secrets).
    if git grep -nEI -e "$pattern" -- . \
        ':(exclude)scripts/check-secrets.sh' \
        ':(exclude)firmware/build' \
        ':(exclude)firmware/managed_components' \
        ':(exclude)docs/flasher/vendor' 2>/dev/null; then
        echo "SECRET? ($label)" >&2
        fail=1
    fi
}

# Private keys.
scan '-----BEGIN [A-Z ]*PRIVATE KEY-----' "private key block"
# Cloud / forge token shapes.
scan 'AKIA[0-9A-Z]{16}' "AWS access key id"
scan 'gh[pousr]_[A-Za-z0-9]{20,}' "GitHub token"
scan 'github_pat_[A-Za-z0-9_]{20,}' "GitHub fine-grained token"
scan 'xox[baprs]-[0-9A-Za-z-]{10,}' "Slack token"
scan 'eyJ[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}\.[A-Za-z0-9_-]{10,}' "JWT (HA long-lived token shape)"
# Device API token shape in a token context. The device token is 32 hex chars; a bare hex string is
# covered below, but a pasted `Authorization: Bearer <32 hex>` or `device_token` field is caught here.
scan 'Bearer[[:space:]]+[0-9a-fA-F]{16,64}([^0-9a-fA-F]|$)' "bearer value (16-64 hex)"
scan 'device_token"?[[:space:]]*:[[:space:]]*"[0-9a-fA-F]{16,64}"' "CYDPROV device_token value"
# Exactly 32 hex chars is the generated device-token shape. Hashes (40/64 hex) and the 34-digit
# model fixture in tests/test_model.c do not match because both ends must be a non-hex boundary, so
# this does not flag test vectors. Vendor bundles are excluded above.
scan '(^|[^0-9a-fA-F])[0-9a-fA-F]{32}([^0-9a-fA-F]|$)' "32-hex string (possible device token or hash)"

# Provisioning lines that carry a real value instead of a placeholder. The leading
# (^|[[:space:]]) and the quote exclusion keep C string literals like "CYDWIFI " from matching.
scan '(^|[[:space:]])CYDWIFI[[:space:]]+[^<"[:space:]]+[[:space:]]+[^<"[:space:]]' "CYDWIFI with a real ssid/password"
scan '(^|[[:space:]])CYDHA[[:space:]]+https?://[^[:space:]]+[[:space:]]+[^<"[:space:]]' "CYDHA with a real token"
scan '(^|[[:space:]])CYDTOKEN[[:space:]]+[^<"[:space:]]' "CYDTOKEN with a real token"

# Generated config or an env file must never be tracked.
for path in $(git ls-files | grep -E '(^|/)\.env($|\.)' | grep -v '\.env\.example$' || true); do
    echo "SECRET? tracked env file: $path" >&2
    fail=1
done
if git ls-files | grep -qE '^firmware/(sdkconfig|sdkconfig\.old)$'; then
    echo "SECRET? generated firmware sdkconfig is tracked" >&2
    fail=1
fi

if [ "$fail" -ne 0 ]; then
    echo "SECRET SCAN FAILED" >&2
    exit 1
fi

echo "secret scan: clean"
