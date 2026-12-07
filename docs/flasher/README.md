# Browser flasher (`docs/flasher/`)

The public install page: <https://niels-emmer.github.io/cyd4agents/>. A visitor opens it in desktop
Chrome or Edge, connects a CYD over USB, and the page writes the firmware with
[esp-web-tools](https://github.com/esphome/esp-web-tools) (Web Serial). No server, no account and no
telemetry — the page is static files.

Published by [`.github/workflows/pages.yml`](../../.github/workflows/pages.yml) on every push to
`main` that touches this directory, and on manual dispatch. Pages is configured with
`build_type=workflow`, so the workflow uploads this directory as the site root.

## Layout

| Path | What |
|---|---|
| `index.html` | The page. Inline CSS, no build step, no external fonts. |
| `manifest.json` | esp-web-tools manifest: chip family and the three part offsets. |
| `bin/bootloader.bin` | ESP-IDF second-stage bootloader, offset `0x1000` (4096). |
| `bin/partition-table.bin` | Partition table, offset `0x8000` (32768). |
| `bin/cyd4agents.bin` | The application, offset `0x10000` (65536). |
| `img/dashboard.png` | Hero screenshot, copied from `sim/reference/dashboard.png`. |
| `vendor/esp-web-tools/` | Pinned, self-contained `install-button.js` plus its Apache-2.0 LICENSE. |

The offsets are the same three the host flasher uses in
[`scripts/fw-flash.sh`](../../scripts/fw-flash.sh) and come from `firmware/partitions.csv`; the
browser installer is esptool with the same addresses.

## Updating the binaries for a new release

Do this from the commit you are releasing (the tag, not a dirty tree):

1. **Build from source.** Do not ship a stale `firmware/build/`.

   ```sh
   git switch main && git pull
   npm run fw:build
   ```

2. **Copy the three artifacts** over the published ones:

   ```sh
   cp firmware/build/bootloader.bin       docs/flasher/bin/bootloader.bin
   cp firmware/build/partition-table.bin  docs/flasher/bin/partition-table.bin
   cp firmware/build/cyd4agents.bin       docs/flasher/bin/cyd4agents.bin
   ```

3. **Sanity-check sizes** (they move a little between builds, but not by orders of magnitude):

   | File | Expected |
   |---|---|
   | `bootloader.bin` | ~26 KB (26,048 bytes at v0.1.0) |
   | `partition-table.bin` | 3 KB (3,072 bytes) |
   | `cyd4agents.bin` | ~1.48 MB (1,482,096 bytes at v0.1.0) |

   An app's build log prints the size and free space; a partition-table change is the only reason
   the offsets would move, and it would also change `scripts/fw-flash.sh`.

4. **Bump the version** in `manifest.json` (`"version"`) and in `index.html` — the `v0.1.0` badge, the
   `cyd4agents 0.1.0` label in the install card, the hero meta line, the release link and the
   `og:description`. The manifest version is what the install dialog displays.

5. **Verify locally** over HTTP (localhost is a secure context, so the button is live):

   ```sh
   python3 -m http.server -d docs/flasher 8000
   # open http://localhost:8000/ and confirm the button is enabled
   curl -sI http://localhost:8000/manifest.json          # 200
   curl -sI http://localhost:8000/bin/cyd4agents.bin     # 200, content-length matches the file
   ```

   Run `npm run check:docs` and `npm run check:secrets` like any other change.

6. **Commit and push to `main`.** The Pages workflow deploys this directory. Then confirm the live
   URLs (index, `manifest.json`, all three `bin/` files) return `200`:

   ```sh
   for p in "" manifest.json bin/bootloader.bin bin/partition-table.bin bin/cyd4agents.bin; do
     curl -s -o /dev/null -w "%{http_code}  $p\n" "https://niels-emmer.github.io/cyd4agents/$p"
   done
   ```

## Notes

- **`new_install_prompt_erase`.** The manifest sets it to `true`, so the dialog offers an *Erase
  device* checkbox. Leaving it unchecked keeps NVS — WiFi, Home Assistant config and the device token
  — which is what you want for an in-place upgrade. The page says so next to the button and in the
  FAQ.
- **Vendored installer.** `vendor/esp-web-tools/install-button.js` is the self-contained ES-module
  bundle of `esp-web-tools@10.5.2` (single file, no imports, no CDN at runtime), fetched from
  `https://esm.sh/esp-web-tools@10.5.2/es2022/dist/web/install-button.bundle.mjs`. SHA-256:
  `b7d41724d6e9d941ef7d3a56532c834393fa1518cbd93395b343acfecd686dde`. It is Apache-2.0; the license
  text sits beside it. Bump the pin deliberately and re-check the file size and the button in a
  browser.
- **This page does not touch the firmware.** It only serves prebuilt artifacts. Changing rendering,
  tools or the protocol is a firmware change and goes through the normal README/CI path.
