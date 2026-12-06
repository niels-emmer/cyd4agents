# AGENTS.md — cyd4agents

A self-contained **agent display and touch surface** on a **CYD** (Sunton ESP32-2432S028R: ESP32,
4 MB flash, **no PSRAM**, ILI9341 landscape 320×240, XPT2046 resistive single-touch). The device
runs its own `esp_http_server`, an **MCP server** (Streamable HTTP, stateless) and a REST mirror. An
agent pushes a declarative screen, a human answers with a tap, and the same board controls **Home
Assistant** on the LAN. **The device is the server.** Nothing runs on a desktop, laptop or host at
runtime; the Node toolchain exists to build, flash and provision only.

This inverts the prior project (`cyd-macropad`), which was a host daemon driving a dumb renderer.
Here the screen model, the prompt, the event ring, the HA poller and the HTTP surface all live on the
ESP32. That inversion is the product, and it is affordable because deleting the host-facing
WebSocket protocol frees about 27 KB of DRAM for the server.

**Status: documentation only.** The build plan is approved and these docs seed the repo; M0 has not
started. There is no firmware, no `package.json`, no simulator and no test suite yet. Everything in
`docs/` describes the **target contract** and is marked with the milestone (`M0`–`M7`) at which it is
expected to become true. Do not read a route, tool or invariant as implemented until its milestone
status says so.

## Documentation split

Two audiences, two entry points, deliberately:

- **`README.md` is the human manual.** What/why, features, quick start (build → flash → provision),
  configuration, usage examples, troubleshooting pointers, repository layout, scripts, testing,
  roadmap and license. A newcomer must be able to clone, build, flash and use the device from the
  README alone.
- **`AGENTS.md` and `docs/` are the agent contract and governance.** This file is the entry point:
  architecture in one paragraph, hardware traps, build/verify commands, conventions, safety, and a
  routing table into `docs/`. The deeper rules (invariants, API, process, decisions) live there.

If a fact is needed to *operate* the device, it belongs in the README. If it is needed to *change* the
device correctly, it belongs here or in `docs/`.

## Architecture in one paragraph

An agent speaks **JSON-RPC 2.0 over `POST /mcp`** (protocol `2025-06-18`, stateless, no SSE) and
everyone else can use the thin **REST mirror** under `/api/*`. Both land in `esp_http_server` behind
one bearer gate. Handlers call into four device-owned stores: `model.c` (a fixed-array `cyd_screen_t`
of up to 8 typed rows), `events.c` (a 16-entry ring plus one pending prompt), `ha.c` (an
`esp_http_client` poller and service caller against HA's REST API) and `store/` (a two-slot SPIFFS
cache of the screen). LVGL renders rows, a modal for `ask`, a banner for `alert`, and a status strip;
touch resolves a tap to a row or an option. The panel renders the cached screen on boot **before the
network starts**, so it is a working dashboard with no agent and no WiFi.

## Read before you act

| Trigger | File |
|---|---|
| Any change to rendering, state, protocol, security, or storage | [`docs/INVARIANTS.md`](docs/INVARIANTS.md) — I1–I14, each with the mechanism that keeps it true |
| Touching the HTTP/MCP contract, tool shapes, screen JSON, limits | [`docs/MCP-API.md`](docs/MCP-API.md) — the full wire contract |
| Planning work or checking what "done" means | [`docs/PLAN.md`](docs/PLAN.md) — M0–M7 with acceptance checks and honest status |
| Understanding why something is shaped oddly | [`docs/DECISIONS.md`](docs/DECISIONS.md) and [`docs/decisions/`](docs/decisions/) — D01–D12 with rejected alternatives |
| Setting up a machine, building, flashing, provisioning, testing over LAN | [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md) |
| Starting or ending any work session (docs + security audit ritual) | [`docs/PROCESS.md`](docs/PROCESS.md) |
| Something does not work | [`docs/DEBUGGING.md`](docs/DEBUGGING.md) — symptom → cause → action |
| Anything involving the network surface or secrets | [`SECURITY.md`](SECURITY.md) and [`docs/threat-models/device.md`](docs/threat-models/device.md) |
| Module boundaries, data flow, pin map, resource budget | [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) |

## Hardware traps

- **Two SPI buses, and they must stay separate.** Display (HSPI/SPI2): CLK 14, MOSI 13, MISO 12,
  CS 15, DC 2, backlight 21. Touch (VSPI/SPI3): CLK 25, MOSI 32, MISO 39, CS 33, IRQ 36. Sharing
  clock/MOSI hangs the display during init and looks exactly like a dead board. Full map:
  [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md#hardware).
- **Landscape 320×240, no PSRAM, 4 MB flash.** The glass addresses 320 columns; a 240-wide
  framebuffer leaves a stale-GRAM band. Never allocate a full framebuffer (150 KB); partial draw
  buffers only, ≤ 15 KB (currently 20 lines = 12,800 bytes). See I1.
- **This panel ignores MADCTL.** A raw `0x36` sweep and `esp_lcd_panel_mirror` both left the image
  unchanged, and the LVGL port's `rotation` flags are forwarded to that same inert register. Never
  "fix" orientation with a register; flip the **pixels** in `mirror_flush()` in
  `firmware/main/display/display.c`. Colour order is **RGB**, not BGR (with BGR the red marker
  renders blue).
- **CH340: DTR and RTS must both be asserted** or the board sits in reset and the UART is mute. All
  four combinations were measured: only `{dtr:true, rts:true}` produces logs. Opening the port
  reboots the board, so anything sent in the first ~2.5 s is lost.
- **USB-only flashing.** There is no OTA partition (D11). `idf.py flash` inside Docker cannot see
  `/dev/cu.usbserial-*` on macOS; build in the container, flash on the host with `esptool`.
- **2.4 GHz WiFi only.** No 5 GHz radio; WPA3-only networks fail. Channels 12–13 need the right
  country code. AP/client isolation silently blocks the device from HA and from the agent.
- **Panel variant is identified by behaviour, not silkscreen.** The original micro-USB board is
  **ILI9341**; dual-USB CYD2USB boards ship ST7789/ILI9342 and stay **white** with the wrong panel
  init. Do not chase a white screen in the theme.

## Build and verify

No script exists yet; these are the M0 targets and their exact meanings. Build firmware in Docker,
flash on the host.

```sh
npm run fw:build    # docker run espressif/idf:release-v6.2 → build/cyd4agents.bin
npm run fw:flash    # host esptool: bootloader/table/app at 0x0/0x8000/0x10000
npm run fw:test     # host clang tests of the pure modules (model JSON, ring, prompt, HA builder)
npm run sim         # host LVGL render of a fixture screen to PNG
npm run sim:check   # CI: render fixture, diff against the committed reference
npm run provision   # serial console: CYDWIFI / CYDHA / CYDTOKEN lines into NVS
```

- **A UI change is verified by the screen model plus the panel.** There is no on-device PNG (D10):
  `screen_get` proves what the device holds, `device_status` proves it is healthy, the simulator
  catches layout regressions in CI, and a human confirms the glass. "It compiles" is not a verdict.
- **A server change is verified over WiFi**, with `curl http://<ip>/health`, then a real MCP client
  (`npx -y mcp-remote http://<ip>/mcp`) or scripted JSON-RPC. If the check needs the board, run it on
  the board.
- **Docker build on a container volume, not a bind mount.** Docker Desktop on macOS truncates files
  written in parallel to a bind mount (`ranlib: file truncated`). `scripts/fw-build.sh` copies in,
  builds, copies out.

## Conventions that follow from the architecture

- **Screens carry geometry and values, never pixels.** A screen document is a title and up to 8 rows;
  the firmware owns every rectangle. An agent cannot place anything at absolute coordinates (I2).
- **The model and protocol path never malloc.** `cyd_screen_t` is fixed arrays, JSON is parsed in
  place with a bounded cursor, and responses go into a static 4 KB buffer (I3).
- **The device is the single state owner.** There is no host daemon, no shadow copy and no
  authoritative file outside NVS/SPIFFS (I14). If a doc or a tool implies a host process at runtime,
  it is wrong.
- **Revisions are monotonic and persisted atomically.** `screen_set` rebuilds, `row_update` patches
  one row in place (no flicker); the store writes the inactive slot, reads it back, then commits the
  NVS pointer (I6).
- **One pending prompt, one shared screen.** A new `ask` replaces the pending one; concurrent writers
  are last-writer-wins. Multi-agent sessions are deferred (D06).
- **Blocking is async, never blocking the worker.** `ask` and `wait_for_answer` use
  `httpd_req_async_handler_begin()` and a semaphore; the HTTP task keeps serving (I10).
- **HA reads are per-entity.** `GET /api/states/<entity>` only — never the full `/api/states` dump,
  which does not fit the 2 KB response buffer (I11).
- **Tool names, row types, limits and partition sizes are one contract.** Change
  [`docs/MCP-API.md`](docs/MCP-API.md), the firmware and the tests together or not at all.

## Non-negotiable safety

- **Every route except `GET /health` passes the bearer gate.** A new route registered outside the one
  gate is a security defect, not a shortcut. `GET /mcp` is `405`, not an unauthenticated listing.
- **The HA long-lived token and the device API token live only in NVS.** They never appear in the
  repo, a screen document, an event, a log line or an agent prompt.
- **Nothing widens access implicitly.** A tool acts on exactly the entity/service the request names;
  there is no "admin" mode, no default entity, no convenience bypass. A refusal is explicit and
  structured.
- **Secrets never enter the repository or a prompt.** Provisioning is a serial console line the
  human types; placeholders in docs are `<ssid>`, `<ha-token>`, `<device-token>`.
- **Plain HTTP is a LAN decision, not an accident.** TLS is absent because there is no PSRAM (D07).
  Do not expose the device to the internet, and do not add a "temporary" open route to work around a
  client that will not speak HTTP.
</content>
