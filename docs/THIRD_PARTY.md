# Third-party dependencies

Every pinned input, with the license as published upstream and the reason it earns its place. **There
is no Node runtime dependency.** The Node toolchain builds, flashes and provisions; it does not ship
to the device and is not needed to use the product.

Adding a dependency: justify it in the PR (what the standard library or an existing dependency cannot
do), record the license, pin the exact version — no `^`, no `~` — and add a row here. See
[`CONTRIBUTING.md`](../CONTRIBUTING.md).

## Firmware inputs (pinned)

| Input | Pin | License | Why |
|---|---|---|---|
| ESP-IDF | `espressif/idf:release-v6.2` | Apache-2.0 | The framework: `esp_http_server`, `esp_http_client`, WiFi, NVS, SPIFFS, `esp_lcd` |
| LVGL | `9.6.0` (git tag) | MIT | The UI renderer: rows, modal, banner, status strip |
| `esp_lvgl_port` | `2.9.0` | Apache-2.0 | LVGL ↔ `esp_lcd` task/lock/flush glue; avoids hand-rolling the port |
| `esp_lcd_ili9341` | `2.1.0` | Apache-2.0 | ILI9341 panel driver; the panel is identified by behaviour (D10) |

All four are pinned exactly in `firmware/main/idf_component.yml`. License values are as published by
upstream (Espressif components are Apache-2.0, LVGL is MIT); re-verify at pin time and on every bump.
`idf_component.yml` declares `idf: ">=6.0.0"`; the build image pins `release-v6.2`.

**Why these and not something else.** ESP-IDF is the only sane way to get `esp_http_server` plus
WiFi plus NVS on this chip. LVGL is the renderer the prior project already proved on this exact
panel, including the partial-draw path that keeps I1 true. `esp_lvgl_port` and `esp_lcd_ili9341` are
the Espressif-maintained glue and driver, so the project does not own panel-init quirks beyond the
`mirror_flush()` correction D10 requires. ESPHome is rejected because it builds its UI at compile
time, which cannot accept a screen at runtime (D01/D02).

## Development only (Node, build-time)

**There are no Node package dependencies today.** `package.json` has no `dependencies` or
`devDependencies`; it only aliases the scripts with `npm run`. The scripts themselves are POSIX `sh`
(`fw-build.sh`, `fw-flash.sh`, `fw-test.sh`, `sim-render.sh`, `sim-check.sh`, `check-secrets.sh`) plus
`python3` for `check-docs.py` and `sim/*.mjs`, and they call `docker`, `esptool.py`, `clang`, `curl`
and `git` from `PATH`.

| Package | Pin | License | Use |
|---|---|---|---|
| — | — | — | none. The simulator uses LVGL 9.6.0 (MIT) fetched at its git tag and Node's built-in modules (`node:fs`, `node:zlib`) to write PNGs |

If the simulator ever needs `pngjs`, or provisioning adds `serialport`, pin the exact version, record
the license here, and keep it in `devDependencies` — never `dependencies`. If a proposed dependency
can be replaced by twenty lines of `node:fs` or a shell command, it is not added.

## Vendored in the browser flasher (served, not shipped to the device)

The static page under `docs/flasher/` runs no build step and fetches nothing at runtime, so the two
browser libraries it needs are committed as pinned single files, each with its license beside it.

| Package | Pin | License | Use |
|---|---|---|---|
| `esp-web-tools` | `10.5.2` (self-contained `install-button.js`) | Apache-2.0 | Web Serial flashing of the three build artifacts |
| `qrcode-generator` | `1.4.4` (`vendor/qrcode/qrcode.js`) | MIT | Renders the MCP-URL QR in the connection card |

Both are vendored verbatim, loaded as local scripts, and never call a CDN; `docs/flasher/README.md`
records the SHA-256 of each file and the update procedure.

## Deliberately absent

- **No Node runtime dependency.** `package.json`, if it exists at all, holds scripts and dev tooling.
  A runtime `dependencies` entry is an architecture change (D09), not a convenience.
- **No TLS stack.** `mbedtls` is present in ESP-IDF, but no server or client TLS is used: the board
  has no PSRAM and HA must be plain HTTP on the LAN (D07).
- **No web framework / JSON library.** The parser is in-place and bounded (I3); a general JSON
  library would allocate and grow the image.
- **No mDNS responder.** Measured at ~50 KB static DRAM would consume the post-D16 heap recovery; v1
  uses a DHCP hostname plus a reservation instead (D08).
- **No screenshot/image codec.** The device never encodes an image (D10).
- **No database / ORM.** State is NVS + two SPIFFS slots.
- **No MQTT client.** HA is reached over its REST API; MQTT would add a broker dependency and a
  second state path (D04).
- **No icon pipeline.** v1 rows are text and controls only; icons are deferred to a PSRAM board.

## Verifying a license

For anything new: OSI-approved (MIT, Apache-2.0, BSD, LGPL — **not** AGPL), actively maintained, no
critical CVE against the pinned version, from a trusted registry or the upstream repository, pinned
exactly. Record the result in this file in the same commit that adds the dependency.
</content>
