# cyd4agents

> A self-contained **agent display and touch surface** on a CYD (ESP32-2432S028R) that serves its own MCP endpoint — an agent pushes a screen, a human taps an answer, and the same board controls Home Assistant. No host process, no daemon, no server at runtime.

**Status: documentation of an approved design; implementation has not started (M0).** The contracts
below are the target. Nothing here is running yet.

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
  flicker; `screen_set` replaces the screen and bumps a monotonic revision.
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
  [`SECURITY.md`](SECURITY.md)). Every route except `/health` requires
  `Authorization: Bearer <device-token>`.

## Tech stack

| Layer | What |
|---|---|
| Device | ESP32 (4 MB flash, **no PSRAM**), ILI9341 320×240 landscape over HSPI, XPT2046 touch over VSPI, CH340 USB-serial |
| Firmware | C, **ESP-IDF 6.2**, LVGL 9.6, `esp_http_server`, `esp_http_client`, SPIFFS, NVS |
| Protocol | MCP Streamable HTTP (JSON-RPC 2.0, stateless, no SSE) + REST mirror, plain HTTP + bearer |
| Provisioning | Serial console lines at 115200 → NVS (`CYDWIFI`, `CYDHA`, `CYDTOKEN`) |
| Build | Docker image `espressif/idf:release-v6.2`; `esptool` on the host for flashing |
| Tooling | Node (≥ 22) **build/flash/provision only** — no runtime dependency |
| Tests | Host clang tests of pure modules; LVGL simulator with pixel-diff in CI |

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

Prerequisites: **Docker** (firmware build), **Node ≥ 22** (dev scripts), **`esptool`** on the host
(`pipx install esptool`), a CYD on USB, and a **2.4 GHz** WiFi network. None of the npm scripts exist
until M0; this is the intended flow.

```sh
git clone https://github.com/niels-emmer/cyd4agents.git
cd cyd4agents
npm run fw:build          # Docker: espressif/idf:release-v6.2 → build/cyd4agents.bin
npm run fw:flash          # host: esptool, autodetects /dev/cu.usbserial-*
```

Provision over the serial console (115200 baud). The device stores these in NVS and prints its URL at
the next boot. Values below are placeholders — never commit real ones.

```sh
npm run provision
# then, at the device console, or via the script:
CYDWIFI <ssid> <password>
CYDHA http://homeassistant.local:8123 <ha-token>
CYDTOKEN <device-token>
```

The device prints `joined "<ssid>" ip=<ip> http://<ip>/mcp`. Point an agent at that URL. Clients that
refuse a plain-HTTP remote can bridge with `mcp-remote` on the agent side:

```sh
npx -y mcp-remote http://<ip>/mcp --header "Authorization: Bearer <device-token>"
```

Verify with `curl`. These three calls are the definition of "it works":

```sh
curl http://<ip>/health
# {"fw":"0.1.0","ip":"192.168.1.50","heap":41200,"wifi":"up","uptime":93}

curl -s http://<ip>/api/device -H "Authorization: Bearer <device-token>"
# {"fw":"0.1.0","ip":"192.168.1.50","heap":41200,"wifi":"up","ha":"up","rev":7,"pendingPrompt":null}

curl -s -X POST http://<ip>/mcp -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"jsonrpc":"2.0","id":1,"method":"tools/list"}'
# {"jsonrpc":"2.0","id":1,"result":{"tools":[ ... 15 tools ... ]}}
```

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
# {"promptId":"p7","option":"yes"}
```

## Configuration

There is no config file and no environment for the running product. Configuration is written to NVS
over the serial console, once.

| Setting | Serial line | Default | Notes |
|---|---|---|---|
| WiFi | `CYDWIFI <ssid> <password>` | — | 2.4 GHz only; WPA2 or mixed mode |
| Home Assistant | `CYDHA <base-url> <ha-token>` | `http://homeassistant.local:8123` | Must be plain HTTP on the LAN; token is stored in NVS |
| Device API token | `CYDTOKEN <device-token>` | — | Bearer for every route except `/health` |

Build-time pins (not runtime configuration) are in [`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md).
The device has **no mDNS** in v1 (D08): use a DHCP reservation so `http://<ip>/mcp` is stable.

## Repository structure

```text
firmware/
  CMakeLists.txt, partitions.csv, sdkconfig.defaults   2.0 MB app + ~1.94 MB SPIFFS (D11)
  main/
    app_main.c, include/board.h                        init order, pin definitions
    display/  touch/                                   ILI9341 + XPT2046, partial draws, calibration
    ui/       ui.c rows.c modal.c banner.c strip.c      LVGL renderer for rows, modal, banner, strip
    model/    model.c model_json.c                      cyd_screen_t, bounded in-place JSON
    events/   events.c prompt.c alerts.c               ring[16], one pending prompt, alerts
    net/      wifi.c httpd.c mcp.c ha.c                server, JSON-RPC dispatcher, HA client
    store/    screen_store.c                            two-slot SPIFFS cache + NVS pointer
    status/   led.c status.c                            RGB LED, backlight, heap heartbeat
sim/                                                    host LVGL renderer for CI visual diffs
tests/                                                  clang host tests of pure modules
scripts/                                                fw-build.sh, fw-flash.sh, provision.mjs, sim-check.mjs
tools/                                                  optional dev CLI (status/screen/ask/ha)
docs/                                                   architecture, API, invariants, process, plan, decisions, debugging
package.json                                            dev tooling only — nothing at runtime
```

## Scripts

Every script is **planned** until M0 lands; none exists in this commit. The table is the contract
`npm run` must satisfy.

| Script | Status | What it does |
|---|---|---|
| `fw:build` | planned (M0) | Build firmware in `espressif/idf:release-v6.2` |
| `fw:flash` | planned (M0) | Flash app + partition table with host `esptool` |
| `fw:test` | planned (M0) | Host clang tests of pure firmware modules |
| `sim` | planned (M6) | Render a fixture screen to a PNG on the host |
| `sim:check` | planned (M6) | Render and pixel-diff against the committed reference |
| `provision` | planned (M1) | Send `CYDWIFI` / `CYDHA` / `CYDTOKEN` over serial |
| `check:docs` | planned (M0) | Links, anchors and the decision index |
| `check:secrets` | planned (M0) | Block credentials and generated config from being committed |

## Testing

Three layers, none of which needs the board for CI:

1. **Host module tests** (`npm run fw:test`) — bounded JSON parse/write, screen-model limits, event
   ring and prompt state machine, HA request building. These are the pure logic.
2. **Simulator** (`npm run sim:check`) — LVGL plus the firmware's own `ui/` code renders fixture
   screens; CI diffs against committed references. This is the only automated visual gate.
3. **On-device checks** — `/health`, `device_status`, the serial heartbeat (`heap=`, `free_block=`,
   `layout=rev`), and real taps. The panel is the visual authority; the human confirms it. There is
   no on-device screenshot (D10).

CI (from M0) runs: firmware build, host module tests, simulator check, docs link check, secret scan.

## Roadmap

Honest state: the design is settled in [`docs/PLAN.md`](docs/PLAN.md); no milestone is implemented.

- **M0–M2** — toolchain and CI; on-device `/health` and WiFi provisioning; the screen model, LVGL
  renderer and SPIFFS persistence.
- **M3–M4** — the MCP layer, then the interaction heart: event ring, alerts, blocking `ask`.
- **M5** — Home Assistant: bound-row polling and service calls.
- **M6–M7** — hardware polish, heap guard, simulator in CI, and the agent ergonomics pack.

Deferred deliberately: icons (text-only rows in v1), audio, OTA, mDNS, free-text input, multi-agent
screens, persistent event history. See [`docs/DECISIONS.md`](docs/DECISIONS.md).

## Contributing

Read [`AGENTS.md`](AGENTS.md) first — it is the contract, and it applies to humans too. The numbered
rules in [`docs/INVARIANTS.md`](docs/INVARIANTS.md) must never break. [`CONTRIBUTING.md`](CONTRIBUTING.md)
has the workflow.

## License

MIT — see [LICENSE](LICENSE).
</content>
