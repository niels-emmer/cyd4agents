# cyd4agents

> A self-contained **agent display and touch surface** on a CYD (ESP32-2432S028R) that serves its own MCP endpoint — an agent pushes a screen, a human taps an answer, and the same board controls Home Assistant. No host process, no daemon, no server at runtime.

**Status: v1 implemented and accepted on hardware.** The firmware builds, flashes, joins WiFi,
serves MCP + REST, renders screens, answers `ask`, runs alerts/events, and persists the screen across
reboots. This document describes the running product. Known gaps, stated honestly: **Home Assistant
is implemented but unconfigured** (no `CYDHA` line has been stored on the accepted unit), **there is
no LVGL simulator yet**, and the **event ring is RAM-only**. The host test suite and CI jobs below
are the source of the verified-on-host claims.

## Documentation

Two audiences, two entry points, deliberately:

- **`README.md` (this file) is the human manual.** What it is, how to build, flash, provision and use
  it, where to look when it breaks. It is sufficient to go from a clone to a working device.
- **[`AGENTS.md`](AGENTS.md) and [`docs/`](docs/) are the agent contract and governance.** Architecture,
  invariants, the wire contract, the session process, decisions and the threat model. An agent — or a
  human changing behaviour — starts at `AGENTS.md`, which routes into `docs/`.

Operator facts live here. Rules for changing the device correctly live there.

## Why

Agents can write text, but they cannot *show* a value in the room or *ask* a person a question
without a screen. A phone or a web app needs an account, a tab, and a host. A CYD is a €15 board with
a 320×240 touchscreen, WiFi and 4 MB of flash: enough to be the whole product.

The distance between "the agent decides" and "the pixels change" should contain no build step and no
middle machine. So the board runs the server: it speaks MCP directly, keeps its own screen state,
persists it across reboots, and renders a live Home Assistant panel even when no agent is connected.

## Features

- **An MCP server on the device.** `POST http://<ip>/mcp`, JSON-RPC 2.0, protocol `2025-06-18`,
  stateless. 15 tools for screens, alerts, questions, events and Home Assistant. A thin REST mirror
  under `/api/*` serves humans, `curl` and scripts.
- **Declarative screens, not pixels.** A screen is a title plus up to 8 typed rows (`status`,
  `action`, `toggle`, `stepper`, `divider`). `row_update` patches one value in place with no
  flicker; `screen_set` replaces the screen and bumps a monotonic revision. The title bar is an
  opt-in compile-time option (`CYD_UI_TITLE_BAR` in `firmware/main/include/ui.h`, off by default),
  so the rows get the height and the bottom status strip is the only chrome.
- **A human answer inside the tool call.** `ask` shows a modal with options and blocks (async, ≤ 25 s
  per call) until the human taps. `wait_for_answer` continues a pending prompt. `alert` is a banner
  that demands attention. Every tap also lands in a 16-entry `events_get` ring.
- **Home Assistant on the LAN.** Bound rows poll `GET /api/states/<entity>` every 5 s; taps call
  `POST /api/services/<domain>/<service>`. The HA long-lived token lives in NVS.
- **It works with nothing attached.** The cached screen is restored from SPIFFS and rendered before
  the network starts. No agent, no WiFi, no host: the panel is still a dashboard.
- **No PSRAM, no problem — by design.** Partial draw buffers only (≤ 15 KB), fixed-array model,
  in-place JSON, static response buffers. Deleting the prior host-facing WebSocket protocol frees
  ~27 KB of DRAM for the server (~14 KB added).
- **Plain HTTP on a trusted LAN, with a token.** TLS is deliberately absent (no PSRAM; see
  [`SECURITY.md`](SECURITY.md)). Every `/api/*`, `/mcp` POST and `/debug/*` route requires
  `Authorization: Bearer <device-token>`; `GET /health` (and its `GET /` alias) is the only public
  surface.

## Tech stack

| Layer | What |
|---|---|
| Device | ESP32 (4 MB flash, **no PSRAM**), ILI9341 320×240 landscape over HSPI, XPT2046 touch over VSPI, CH340 USB-serial |
| Firmware | C, **ESP-IDF 6.2**, LVGL 9.6, `esp_http_server`, `esp_http_client`, SPIFFS, NVS |
| Protocol | MCP Streamable HTTP (JSON-RPC 2.0, stateless, no SSE) + REST mirror, plain HTTP + bearer |
| Provisioning | Serial console lines at 115200 → NVS (`CYDWIFI`, `CYDHA`, `CYDTOKEN`) |
| Build | Docker image `espressif/idf:release-v6.2`; `esptool` on the host for flashing |
| Tooling | Node (≥ 22) **build/flash/provision only** — no runtime dependency, and the build scripts themselves are POSIX `sh` |
| Tests | Host `clang` tests of the pure modules (`npm run fw:test`); no simulator yet |

## Hardware

The target is the **Sunton ESP32-2432S028R** ("CYD"), original micro-USB revision (the CYD2USB
revision adds USB-C and different panel batches). Sources: [board overview](https://www.espboards.dev/esp32/cyd-esp32-2432s028/)
· [datasheet](https://cdn.espboards.net/boards/cyd-esp32-2432s028/docs/datasheet.pdf).

| Part | Detail |
|---|---|
| SoC | ESP32 dual-core @ 240 MHz, **520 KB SRAM**, **4 MB flash**, **no PSRAM** |
| Display | 2.8" 240×320 TFT, **ILI9341**; some later batches ship **ST7789** (wrong variant = white screen) |
| Touch | XPT2046, resistive, single-point |
| Serial | CH340 UART bridge (no native USB) |
| RGB LED | **active-low**: R GPIO4, G GPIO16, B GPIO17 |
| Extras | backlight GPIO21, speaker GPIO26 (8002A amp, DAC2), LDR GPIO34, BOOT GPIO0 |
| Free | GPIO22, GPIO27; GPIO35 is input-only |

| Function | Pins | Bus |
|---|---|---|
| Display (HSPI) | SCK 14, MOSI 13, MISO 12, CS 15, DC 2, BL 21 | SPI2 |
| Touch (VSPI) | CLK 25, MOSI 32, MISO 39, CS 33, IRQ 36 | SPI3 |
| microSD (unused) | CS 5, CLK 18, MISO 19, MOSI 23 | SPI3, separate CS |

Two SPI buses, and they stay separate: sharing clock/MOSI hangs the display during init. There is no
PSRAM, so the display draws in partial buffers and never allocates a full framebuffer. Construction
notes and the full pin rationale are in [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md#hardware);
symptoms and fixes are in [`docs/DEBUGGING.md`](docs/DEBUGGING.md).

## Quick start

Prerequisites: **Docker** (firmware build), **Node ≥ 22** (only to run the `npm run` aliases; the
scripts are POSIX `sh`), **`esptool.py`** on the host (`pipx install esptool`), **`clang`** for host
tests, a CYD on USB, and a **2.4 GHz** WiFi network.

```sh
git clone https://github.com/niels-emmer/cyd4agents.git
cd cyd4agents
npm run fw:build          # Docker: espressif/idf:release-v6.2 -> firmware/build/cyd4agents.bin
npm run fw:flash          # host: esptool, autodetects /dev/cu.usbserial-*
npm run fw:test           # host: clang tests of the pure modules (no board)
```

Provision over the serial console (115200 baud). There is **no `npm run provision` script yet** —
send the lines directly, or via `screen`/`cu`. The device stores them in NVS and prints its URL at
the next boot. Values below are placeholders — never commit real ones.

```sh
CYDWIFI <ssid> <password>
CYDHA http://homeassistant.local:8123 <ha-token>     # optional; HA is unconfigured as shipped
CYDTOKEN <device-token>                              # optional; 16..64 chars, else one is generated
```

The device prints `joined "<ssid>" ip=<ip> http://<ip>/mcp`, and on first boot also prints a generated
`api token: <32 hex chars>` once. Point an agent at that URL. Clients that refuse a plain-HTTP remote
can bridge with `mcp-remote` on the agent side:

```sh
npx -y mcp-remote http://<ip>/mcp --header "Authorization: Bearer <device-token>"
```

The accepted reference unit currently runs at **`http://192.168.101.220`**; your device prints its
own address (there is no mDNS in v1 — give it a DHCP reservation).

Verify with `curl`. These three calls are the definition of "it works":

```sh
curl http://<ip>/health
# {"fw":"0.1.0","ip":"192.168.101.220","heap":79120,"wifi":true,"uptime":93}

curl -s http://<ip>/api/device -H "Authorization: Bearer <device-token>"
# {"fw":"0.1.0","ip":"192.168.101.220","heap":79120,"freeBlock":57344,"wifi":true,"ha":false,"rev":7,"pendingPrompt":null}

curl -s -X POST http://<ip>/mcp -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"jsonrpc":"2.0","id":1,"method":"tools/list"}'
# {"jsonrpc":"2.0","id":1,"result":{"tools":[ ... 15 tools ... ]}}
```

`wifi` and `ha` are JSON booleans in the firmware, not `"up"`/`"down"` strings.

Push a screen (the full schema is in [`docs/MCP-API.md`](docs/MCP-API.md)):

```sh
curl -s -X POST http://<ip>/api/screen -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' -d @screen.json
```

```json
{
  "title": "Home",
  "rows": [
    {"id":"living","type":"status","label":"Living","value":"21.5","unit":"°C","tone":"ok"},
    {"id":"klight","type":"toggle","label":"Kitchen light","on":true,"entity":"light.kitchen"},
    {"id":"scene","type":"action","label":"Good night","action":{"kind":"ha_scene","entity":"scene.good_night"}}
  ]
}
```

Ask a question and get the tap back in the same call:

```sh
curl -s -X POST http://<ip>/api/ask -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' --max-time 30 \
  -d '{"agent":"Claude","question":"Deploy to production?","options":[{"id":"yes","label":"Yes"},{"id":"no","label":"No"}],"timeoutMs":25000}'
# {"promptId":7,"option":"yes"}          (promptId is an integer, not "p7")
```

A timeout returns `{"promptId":7,"timeout":true}` and leaves the prompt pending; a second `ask` while
one is pending replaces it and returns `{"promptId":7,"replaced":true}`.

## Configuration

There is no config file and no environment for the running product. Configuration is written to NVS
over the serial console, once.

| Setting | Serial line | Default | Notes |
|---|---|---|---|
| WiFi | `CYDWIFI <ssid> <password>` | — | 2.4 GHz only; WPA2 or mixed mode |
| Home Assistant | `CYDHA <base-url> <ha-token>` | `http://homeassistant.local:8123` | Must be plain HTTP on the LAN; token is stored in NVS |
| Device API token | `CYDTOKEN <device-token>` | generated (32 hex chars) and printed once at first boot | 16..64 chars when set explicitly; bearer for every route except `/health` |

Backlight brightness (`set_brightness` / `POST /api/brightness`) applies immediately but is **not
persisted** across a reboot in v1 (the boot value is 100%). Build-time pins (not runtime
configuration) are in [`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md). The device has **no mDNS** in v1
(D08): use a DHCP reservation so `http://<ip>/mcp` is stable.

## Repository structure

This is the tree as it exists, not a target. The renderer lives in a single `ui/ui.c` plus the capture
hook; events, prompts and alerts share `events/events.c`.

```text
firmware/
  CMakeLists.txt, partitions.csv, sdkconfig.defaults   2.0 MB app + ~1.94 MB SPIFFS (D11)
  README.md                                             firmware-specific notes
  main/
    app_main.c, app.c, include/board.h                 init order, compiled welcome/ready screens, pins
    display/  touch/                                   ILI9341 + XPT2046, partial draws, calibration
    ui/       ui.c capture.c                           LVGL rows/modal/banner/strip + PPM capture hook
    model/    model.c model_json.c                      cyd_screen_t, bounded in-place JSON
    events/   events.c                                  ring[16], one pending prompt, alerts, presence
    net/      wifi.c httpd.c mcp.c ha.c provision.c     server, JSON-RPC dispatcher, HA client, serial NVS
    store/    screen_store.c                            single-slot SPIFFS cache (/spiffs/screen.json)
    status/   status.c                                  RGB status LED
    json.c, args.c                                      bounded JSON cursor + argument lookups
sim/                                                    NOT IMPLEMENTED — no simulator yet
tests/                                                  clang host tests of the pure modules
scripts/                                                fw-build.sh, fw-flash.sh, fw-test.sh, check-secrets.sh, check-docs.py
docs/                                                   architecture, API, invariants, process, plan, decisions, debugging, display hardware
package.json                                            npm script aliases only — no runtime dependency
```

## Scripts

These scripts exist now. `provision`, `sim` and `sim:check` do **not** exist yet.

| Script | Status | What it does |
|---|---|---|
| `fw:build` | working | Build firmware in `espressif/idf:release-v6.2` (Docker volume) |
| `fw:flash` | working | Flash bootloader + table + app with host `esptool` |
| `fw:test` | working | Host `clang` tests of the pure modules (JSON, model, events, args) |
| `check:secrets` | working | Fail the build if a credential shape is committed |
| `check:docs` | working | Check local Markdown links and heading anchors |
| `provision` | not implemented | Send `CYDWIFI` / `CYDHA` / `CYDTOKEN` over serial |
| `sim` / `sim:check` | not implemented | Host LVGL render + pixel diff (no simulator yet) |

## Testing

Two layers exist; the third is planned:

1. **Host module tests** (`npm run fw:test`) — bounded JSON parse/write and malformed input, screen
   model validation and limits, event-ring overflow/drop counting, and MCP argument lookups. These
   are the pure logic and run without ESP-IDF or a board.
2. **On-device checks** — `/health`, `device_status`, the serial heartbeat (`heap=`, `free_block=`,
   `rev=`), real taps, and the two bearer-gated development endpoints
   (`GET /debug/screen.ppm`, `POST /debug/click`). The panel is the visual authority; the human
   confirms it. There is no on-device PNG (D10).
3. **Simulator** (`sim:check`) — **not implemented yet.** CI therefore has no automated visual gate;
   a UI change is confirmed on the panel.

CI runs the fast jobs (host tests, secret scan, docs link/anchor check) on every push, plus an
optional, clearly-separate ESP-IDF container build job that needs Docker/network.

## Roadmap

Honest state: M0–M5 are essentially delivered on hardware; M6–M7 are partial. See
[`docs/PLAN.md`](docs/PLAN.md) for the per-milestone status and the known gaps.

- **M0–M2** — toolchain, host tests, CI (fast jobs), on-device `/health` + WiFi provisioning, screen
  model, LVGL renderer and SPIFFS persistence: **delivered**.
- **M3–M4** — MCP layer, event ring, alerts, blocking `ask`: **delivered**.
- **M5** — Home Assistant: client + poller delivered; **unconfigured on the accepted unit** (no HA URL
  or token stored), so M5's hardware check is not yet run here.
- **M6–M7** — brightness, RGB status, reconnect/backoff, offline render, dev endpoints: delivered.
  Simulator in CI: **not done**. Client-config/ergonomics pack: partial (`mcp-remote` documented).

Deferred deliberately: icons (text-only rows in v1), audio, OTA, mDNS, free-text input, multi-agent
screens, persistent event history, always-on subscriber. See [`docs/DECISIONS.md`](docs/DECISIONS.md).

## Contributing

Read [`AGENTS.md`](AGENTS.md) first — it is the contract, and it applies to humans too. The numbered
rules in [`docs/INVARIANTS.md`](docs/INVARIANTS.md) must never break. [`CONTRIBUTING.md`](CONTRIBUTING.md)
has the workflow.

## License

MIT — see [LICENSE](LICENSE).
</content>
