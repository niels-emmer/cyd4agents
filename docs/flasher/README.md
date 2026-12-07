# Browser flasher (`docs/flasher/`)

The public install page: <https://niels-emmer.github.io/cyd4agents/>. A visitor opens it in desktop
Chrome or Edge, connects a CYD over USB, and the page writes the firmware with
[esp-web-tools](https://github.com/esphome/esp-web-tools) (Web Serial). No server, no account and no
telemetry — the page is static files.

After flashing, the same page provisions the board and then shows a connection card with the IP, the
MCP URL, a generated device token, copyable Claude Code / `mcpServers` snippets and a QR code. The
token is generated in the page and never logged or stored.

The page opens on the two steps most visitors need: **Step 1 — Flash** (the esp-web-tools button) and
**Step 2 — Configure** (the setup form) side by side on a desktop, stacked on a phone. A successful
install flips the step state and scrolls to the form; the same form is one click away through the
*Next: configure the board* button under the install card. The screenshot, the flash guide, the
checklist, the terminal reference and the FAQ sit below that flow.

Published by [`.github/workflows/pages.yml`](../../.github/workflows/pages.yml) on every push to
`main` that touches this directory, and on manual dispatch. Pages is configured with
`build_type=workflow`, so the workflow uploads this directory as the site root.

## Layout

| Path | What |
|---|---|
| `index.html` | The page. Inline CSS, no build step, no external fonts. Opens on the two-step flow (flash, then configure); marketing and reference sections below. |
| `setup.js` | Setup form: generates/validates the device token, writes one `CYDPROV` line, reads the ack and the post-reboot join line, then renders the connection card. |
| `setup.test.mjs` | Host tests for the pure helpers in `setup.js` (token generation/validation and serial-log parsing). |
| `manifest.json` | esp-web-tools manifest: chip family and the three part offsets. |
| `bin/bootloader.bin` | ESP-IDF second-stage bootloader, offset `0x1000` (4096). |
| `bin/partition-table.bin` | Partition table, offset `0x8000` (32768). |
| `bin/cyd4agents.bin` | The application, offset `0x10000` (65536). |
| `img/dashboard.png` | Hero screenshot, copied from `sim/reference/dashboard.png`. |
| `vendor/esp-web-tools/` | Pinned, self-contained `install-button.js` plus its Apache-2.0 LICENSE. |
| `vendor/qrcode/` | Pinned `qrcode-generator@1.4.4` (MIT) and its LICENSE; renders the MCP-URL QR in the page. |

The offsets are the same three the host flasher uses in
[`scripts/fw-flash.sh`](../../scripts/fw-flash.sh) and come from `firmware/partitions.csv`; the
browser installer is esptool with the same addresses.

## Device token, connection card and demo mode

- **The token is generated in the page.** On load `crypto.getRandomValues` produces 32 hex characters
  and prefills *Device token*. **Regenerate** makes a new one. The field stays editable, accepts
  16–64 hex, and clearing it switches to the firmware path: the board prints
  `generated api token: <hex>` once on first boot and the page captures that line instead.
- **Provisioning does not stop at the ack.** After
  `provisioned wifi=<0|1> ha=<0|1> token=<0|1>` the firmware calls `esp_restart()`. `setup.js` keeps
  the serial port open for up to 20 s, reads through the reboot, and captures
  `joined "<ssid>" ip=<ip>` (and a first-boot token if one was emitted). It then shows the connection
  card: device IP, `http://<ip>/mcp`, the token with **Copy**, Claude Code and `mcpServers` snippets,
  and a QR code for the MCP URL. The card also notes the `cyd4agents` DHCP hostname
  (`http://cyd4agents.lan/mcp` on routers that resolve local names) and suggests saving the token in
  a password manager.
- **The token never leaves the card.** It is written with `textContent` into the card, never logged,
  never placed in a URL or in the QR code (the QR is the MCP URL only), and never written to
  `localStorage`, cookies or an HTML attribute. Copy uses the Clipboard API with a hidden-textarea
  fallback.
- **The QR is local.** `vendor/qrcode/qrcode.js` is `qrcode-generator@1.4.4` by Kazuhiko Arase,
  MIT-licensed, vendored as a classic `<script>`. The page renders the SVG from the library's module
  matrix, so there is no CDN or network call at runtime.
- **Demo mode.** Append `?demo=1` to render the connection card with sample values and no serial port.
  This is how the 1280 px and 390 px layout checks and screenshots are produced.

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
   | `bootloader.bin` | ~26 KB (26,048 bytes at v0.2.5) |
   | `partition-table.bin` | 3 KB (3,072 bytes) |
   | `cyd4agents.bin` | ~1.42 MB (1,489,824 bytes at v0.2.5) |

   An app's build log prints the size and free space; a partition-table change is the only reason
   the offsets would move, and it would also change `scripts/fw-flash.sh`.

4. **Bump the version** in `manifest.json` (`"version"`) and in `index.html` — the `cyd4agents <version>`
   line in the install card, the hero meta line, the release link and the `og:description`. The
   manifest version is what the install dialog displays.

5. **Verify locally** over HTTP (localhost is a secure context, so the button is live):

   ```sh
   python3 -m http.server -d docs/flasher 8000
   # open http://localhost:8000/ and confirm the button is enabled
   # open http://localhost:8000/?demo=1 for the connection card at 1280 px and 390 px
   curl -sI http://localhost:8000/manifest.json          # 200
   curl -sI http://localhost:8000/bin/cyd4agents.bin     # 200, content-length matches the file
   node --test docs/flasher/setup.test.mjs               # token + serial-log helpers
   ```

   Run `npm run check:docs` and `npm run check:secrets` like any other change. Two checks that need a
   browser can be scripted: the demo page should produce an empty console and
   `document.documentElement.scrollWidth === clientWidth` at both widths, and the rendered QR should
   decode to the MCP URL. Also check the fold: at 1280×800 both step cards must fit with the
   *Provision over USB* button visible; at 390×844 the whole Step 1 card must fit and Step 2 must
   follow immediately below it with no horizontal overflow.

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
- **The setup form is the browser half of `CYDPROV`.** `setup.js` mirrors the firmware's field limits
  (`firmware/main/include/provision_json.h`, host-tested in `tests/test_provision.c`): SSID ≤ 32,
  passphrase ≤ 64, plain-`http://` URL ≤ 96, HA token ≤ 512, device token 16–64 hex, at least one
  field, and SSID/passphrase as a pair. Change both together, and check that an invalid value is
  rejected in the page before a port is opened. The page generates a 32-hex token by default; a
  cleared field is valid and falls back to the firmware's one-time `generated api token: <hex>` line.
- **The form resends until the board answers.** The CH340 link drops bytes: on hardware a 300-byte
  line arrived as 39/167/843-byte fragments with a lazy poll. Each attempt carries identical values
  through the same NVS store, so a repeat is harmless; the form stops at
  `provisioned wifi=<0|1> ha=<0|1> token=<0|1>` and the board restarts itself. It then keeps reading
  for up to 20 s to catch `joined "<ssid>" ip=<ip>`, which is where the connection card's IP comes
  from. It also releases DTR and RTS after opening, because with both asserted this board's RX path
  goes mute.
- **Vendored QR generator.** `vendor/qrcode/qrcode.js` is `qrcode-generator@1.4.4` from
  `https://cdn.jsdelivr.net/npm/qrcode-generator@1.4.4/qrcode.js`, MIT-licensed (Kazuhiko Arase).
  SHA-256: `18ae399f81182bc9de916e9c77b195df20cc58d6f2d55a62b085a299f1bf1780`, 56,694 bytes. It is
  loaded as a classic script before the module; bump the pin deliberately and re-check the QR in a
  browser.
- **This page does not touch the firmware.** It only serves prebuilt artifacts and, through the setup
  form, the provisioning line. Changing rendering, tools or the protocol is a firmware change and
  goes through the normal README/CI path.

## Verification limits

The native Web Serial port picker cannot be driven by automation. Headless checks cover the page
around it — render, console, layout overflow at 1280 px and 390 px, the demo card, copyable snippets
and QR decode — but a real `CYDPROV` round-trip (including reading `joined "<ssid>" ip=<ip>`) still
needs a board, a human click on **Provision over USB**, and the operating system's port dialog.
