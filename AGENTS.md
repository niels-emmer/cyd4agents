# AGENTS.md — cyd4agents

A self-contained **agent display and touch surface** on a **CYD** (Sunton ESP32-2432S028R: ESP32,
4 MB flash, **no PSRAM**, ILI9341 landscape 320×240, XPT2046 resistive single-touch). The device
runs its own `esp_http_server`, an **MCP server** (Streamable HTTP, stateless) and a REST mirror. An
agent pushes a declarative screen, a human answers with a tap, and the same board controls **Home
Assistant** on the LAN. **The device is the server.** Nothing runs on a desktop, laptop or host at
runtime; the Node toolchain exists to build, flash and provision only.

This inverts the prior project (`cyd-macropad`), which was a host daemon driving a dumb renderer.
Here the screen model, the prompt, the durable event history, the display policy, the HA poller and
the HTTP surface all live on the ESP32. That inversion is the product, and it is affordable because deleting the host-facing
WebSocket protocol frees about 27 KB of DRAM for the server.

**Status: v3 integration — implemented and hardware-accepted.** The v2 integration merged five worker
branches (two-slot store, HA validation/attrs/config, hidden title bar, HTTP fixes, simulator) and
added the HA-config surface, self-describing `tools/list` (21 tools today), `help`, public discovery
and async `/api/events/wait`. The v3 integration merged three more: `ha_scenes` now lists every HA
scene through one fixed `/api/template` (D15), the LED is state-driven with WiFi recovery and a heap
guard that refuses heavy work with a structured `503`, and M10 adds the slate/paper/contrast theme
presets and a polished UI. **0.2.3** replaces LVGL's fixed 64 KB pool with the ESP-IDF heap
([D16](docs/decisions/D16-lvgl-clib-malloc.md)) and ships the security quick wins: `/debug/*` is
compiled out of release images, the MCP heap guard re-checks the decoded tool name, one blocking wait
runs at a time, `/health` is `{ok,uptime}` only, and the secret scan covers the device token.
**0.2.4** adds LAN onboarding without mDNS: the browser flasher generates a device token and ends
with a connection card (IP, MCP URL, copyable token, agent snippets and a QR code), and the board
announces the DHCP hostname `cyd4agents` (D08), exposed in `device_status`, discovery and the status
sheet. **0.2.5** fixes the unprovisioned boot loop (F17): the TCP/IP stack comes up unconditionally
before the HTTP server ([I15](docs/INVARIANTS.md)), so a board with no credentials is a working local
display instead of a ~2.6 s reset loop, and the flasher page opens on a two-step flash → configure
flow. **0.2.6** adds the generic `entity` row (12 whitelisted HA domains, a fixed action → service
sheet) and `ha_entities` (the 20th tool, domain discovery through one fixed template), and moves every
UI-initiated HA call off the LVGL task onto the HA worker's bounded FIFO (H2, [D17](docs/decisions/D17-tap-ha-dispatch-off-lvgl-task.md)/[I16](docs/INVARIANTS.md)). **0.2.7** moved idle static buffers to checked heap and coalesced value-only saves; **0.2.8** added
the climate row title dot. M13 added the tappable message detail sheet and device-stamped SNTP
timestamps (D18). **M14 (the NTP follow-ups) is implemented and flashed on the accepted reference
unit:** a durable, wall-clock-stamped SPIFFS event journal (D19, appends flushed from the
housekeeping tick by D24), a `timer` row and scheduled `alert {at}` (D20), an `ha_event` action that
fires a Home Assistant event on tap (D21), a persisted display policy for quiet hours and a
day/night theme schedule (D22), and a `clock` row plus the footer date-time and `device_status`
`time`/`synced`/`tzOffsetMin` (D23). **0.3.0** packages M13/M14 and the review fixes (version string
`0.3.0` in the firmware, the browser flasher bins/manifest/page). **12 row types, 21 tools, 27
simulator fixtures, 20 host test binaries.** On-device checks for M14 cover the API surface over WiFi (tools/list, device_status,
display_config, events, aliveness) and the human confirmed the display on the panel after the
review-fix image (the footer date-time and clock-row rendering are accepted on the glass; no
`/debug/screen.ppm` capture yet). Interactive/HA checks still pending: timer sheet, scheduled
`alert {at}`, a real `ha_event` automation, quiet-hours dimming/night theme. **Home Assistant is
configured** on the accepted reference unit. `docs/PLAN.md` carries the honest per-milestone status;
do not assume a route/tool is implemented merely because it is documented — check `firmware/main/`
and the live `/health`.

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
one bearer gate, except three designed public routes (`/health`, `/`, `/.well-known/mcp.json`).
Handlers call into five device-owned stores: `model.c` (a fixed-array `cyd_screen_t` of up to 8 typed
rows, including the generic HA `entity` row, the timer and the clock), `events.c` (a durable
64-record event journal with a 16-entry RAM ring plus one pending prompt), `ha.c` (an
`esp_http_client` poller, validated service calls, tap-fired `ha_event` events and write-only
runtime config against HA's REST API), `store/` (a two-slot SPIFFS cache of the screen plus an NVS
pointer) and `display/policy.c` (the persisted quiet-hours / theme-schedule policy in NVS). LVGL renders rows, a modal for `ask`, a
banner for `alert`, and a status strip; touch resolves a tap to a row or an option. Blocking waits
(`ask`, `wait_for_answer`, `/api/events/wait`) run off the HTTP worker on both `/mcp` and `/api`. The
panel renders the cached screen on boot **before the network starts**, so it is a working dashboard
with no agent and no WiFi. The TCP/IP stack itself is initialised unconditionally, before the HTTP
server and whether or not credentials exist (I15), so an unprovisioned board boots to that screen
instead of resetting.

## Read before you act

| Trigger | File |
|---|---|
| Any change to rendering, state, boot order, protocol, security, or storage | [`docs/INVARIANTS.md`](docs/INVARIANTS.md) — I1–I17, each with the mechanism that keeps it true |
| Touching the HTTP/MCP contract, tool shapes, screen JSON, limits | [`docs/MCP-API.md`](docs/MCP-API.md) — the full wire contract |
| Planning work or checking what "done" means | [`docs/PLAN.md`](docs/PLAN.md) — M0–M14 with acceptance checks and honest status |
| Understanding why something is shaped oddly | [`docs/DECISIONS.md`](docs/DECISIONS.md) and [`docs/decisions/`](docs/decisions/) — D01–D24 with rejected alternatives |
| Setting up a machine, building, flashing, provisioning, testing over LAN | [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md) |
| Starting or ending any work session (docs + security audit ritual) | [`docs/PROCESS.md`](docs/PROCESS.md) |
| Something does not work | [`docs/DEBUGGING.md`](docs/DEBUGGING.md) — symptom → cause → action |
| Anything involving the network surface or secrets | [`SECURITY.md`](SECURITY.md) and [`docs/threat-models/device.md`](docs/threat-models/device.md) |
| Module boundaries, data flow, pin map, resource budget | [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md) |
| Panel variant, washed-out colours, LVGL stack overflow on tap | [`docs/DISPLAY-HARDWARE.md`](docs/DISPLAY-HARDWARE.md) |
| Bringing up the board itself: pins, flash layout, web flasher, DRAM budget | [`docs/CYD-HARDWARE.md`](docs/CYD-HARDWARE.md) — field guide from the original bring-up |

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
- **Washed-out/grey blacks are panel init, not the theme.** IDF's default ILI9341 power/VCOM/gamma
  table leaves this panel's blacks lifted. `display.c` overrides it with the classic CYD/Adafruit
  vendor table (`0xCF, 0xED, 0xE8, 0xCB, 0xC0, 0xC1, 0xC5 3E 28, 0xC7 86, 0xE0, 0xE1`). Do not
  lighten the theme to compensate; it only looks right on one board.
- **The LVGL task stack is 10 KB for a reason.** Tap handlers build a `cyd_screen_t` (~2 KB) on the
  LVGL task; a 6 KB stack overflowed and rebooted the board right after the tap event. If you add a
  large local to a tap/flush handler, raise `port_config.task_stack` in `display.c`.
- **There is no RTC.** The device has no battery-backed clock: `time/clock.c` starts SNTP
  (`pool.ntp.org`) once WiFi has an IP (idempotent call from `refresh_status()` in the heartbeat
  loop, so the first request does not race DHCP), and `cyd_clock_epoch()` reports 0 until the clock
  is plausible (>= 2024-01-01). Message `ts`/event `at` stamps, the `clock` row, the footer
  date-time, quiet hours, the day/night theme and `alert {at}` all depend on it; an offline board or
  a pre-sync row shows no timestamp / `--:--` / a blank footer rather than a fabricated time. The
  display policy's `tzOffsetMin` is a **fixed offset** (no DST rules — update it across DST). Host
  tests link the stub in `tests/stubs/`.

## Build and verify

```sh
npm run fw:build      # docker run espressif/idf:release-v6.2 -> firmware/build/cyd4agents.bin
npm run fw:flash      # host esptool: bootloader/table/app at 0x1000/0x8000/0x10000
npm run fw:test       # host clang tests of the pure modules and sim fixtures
npm run sim:check     # host LVGL render + pixel diff (the CI visual gate)
npm run check:secrets # credential/secret scan over the tree
npm run check:docs    # local Markdown links, heading anchors and the decision index
```

`provision` does **not** exist yet. To provision, type the lines on the serial console (115200):
`CYDPROV {"ssid":…,"password":…,"ha_url":…,"ha_token":…,"device_token":…}` (one JSON object, any
subset, spaces allowed; it acks `provisioned wifi=<0/1> ha=<0/1> token=<0/1>` and reboots), or the legacy
`CYDWIFI <ssid> <password>`, `CYDHA <base-url> <long-lived-token>`, `CYDTOKEN <device-token>`.
`CYDRESTART` reboots on demand. HA can
also be configured at runtime with `ha_config_set` / `POST /api/ha/config`; the token is never
returned. The device prints `joined "<ssid>" ip=<ip> http://<ip>/mcp` and, on first boot, a generated
`api token: <32 hex>` once. The accepted reference unit is at `http://<cyd-ip>`; use
`Authorization: Bearer <device-token>` on `/mcp` and `/api/*`.

- **A UI change is verified by the screen model, the simulator and the panel.** `screen_get` proves
  what the device holds, `sim:check` catches a pixel regression on the host, `device_status` proves it
  is healthy, `/debug/screen.ppm` (development build only) shows the framebuffer, and a human confirms
  the glass. "It compiles" is not a verdict.
- **A server change is verified over WiFi**, with `curl http://<ip>/health`, then a real MCP client
  (`npx -y mcp-remote http://<ip>/mcp`) or scripted JSON-RPC. If the check needs the board, run it on
  the board.
- **Docker build on a container volume, not a bind mount.** Docker Desktop on macOS truncates files
  written in parallel to a bind mount (`ranlib: file truncated`). `scripts/fw-build.sh` copies in,
  builds, copies out.

## Conventions that follow from the architecture

- **Screens carry geometry and values, never pixels.** A screen document is a title and up to 8 rows;
  the firmware owns every rectangle. An agent cannot place anything at absolute coordinates (I2).
- **Time is one source, shown honestly.** The `clock` row, the footer date-time and the quiet-hours
  window all use the same SNTP epoch plus the display policy's `tzOffsetMin`; while unsynced they
  show placeholders (`--:--` / blank), never a guessed time. Pure formatters live in `ui_logic.h`.
- **The display policy is device configuration, not screen content.** Quiet hours, `quietBrightness`,
  the fixed UTC offset and the day/night theme schedule live in NVS (`display_config`, D22) so a
  `screen_set` cannot wipe them; the schedule overrides only the rendered preset (the document's
  `theme` is untouched), a pending prompt always shows at the user brightness, and an explicit
  `set_brightness` inside quiet hours wakes the panel for the rest of that window. It is
  heap-guarded like `ha_config_set` (its set path writes NVS) and the heartbeat applies it.
- **Timer runtime and scheduled alerts are RAM-only by design (D20).** A reboot returns a timer to
  idle at its full duration and forgets a pending `alert {at}`; completion (DONE + alert +
  `timer_done`) is device-owned from the 500 ms tick, and a control that changes nothing emits no
  event. `row_update` on a timer or clock row accepts `label` only. **HA actions fire only what the
  document names**: `ha_event` posts to a fixed `[a-z0-9_]+` path on the configured HA endpoint
  with a JSON-escaped string payload (D21) — never a caller-chosen URL.
- **Journal appends are flushed by the housekeeping tick (D24, I17).** `cyd_events_add` writes only
  the RAM ring; `cyd_events_flush` appends (and compacts) on the 500 ms tick task so no SPIFFS write
  runs on the LVGL task. `events_get` merges un-flushed ring events; a power cut loses ≤ ~500 ms
  (≤ 16 events).
- **A tapped `message` row opens a read-only detail sheet.** The row is a two-line preview with a
  tap arrow; the sheet shows sender + device-stamped UTC `ts` + the full scrollable text and a close
  icon (backdrop tap also closes). `ts` is device-owned: stamped via SNTP when content changes,
  preserved for unchanged content/round-trips/offline restores, re-stamped by `row_update {value}`,
  and omitted while the clock is unset ([MCP-API.md](docs/MCP-API.md#rows), [D18](docs/decisions/D18-message-detail-sheet-sntp.md)).
- **The model is fixed arrays and JSON is parsed in place.** `cyd_screen_t` is fixed arrays and the
  parser is a bounded cursor. The transport allocates one checked, bounded 4 KB body per request and
  streams the reply: `tools/list` straight from its static string, a `tools/call` through a small
  emitter, so no whole-response buffer exists. That is the accepted design under
  I3/[D13](docs/decisions/D13-bounded-transient-allocations.md), not a licence for unbounded or
  leaking allocation. No allocation happens per model row.
- **The device is the single state owner.** There is no host daemon, no shadow copy and no
  authoritative file outside NVS/SPIFFS (I14). If a doc or a tool implies a host process at runtime,
  it is wrong.
- **Revisions are monotonic and persisted atomically.** `screen_set` rebuilds, `screen_edit` applies
  one small document (`clear`/`delete`/`set`/`title`/`theme`) and `row_update` patches one row in
  place (no flicker); the store writes the inactive slot, reads it back, then commits the NVS pointer
  (I6). An edit or set that changes nothing does not bump `rev` or write SPIFFS.
- **One pending prompt, one shared screen.** A new `ask` replaces the pending one; concurrent writers
  are last-writer-wins. Multi-agent sessions are deferred (D06).
- **Blocking waits never stall the server.** `ask`, `wait_for_answer` and `/api/events/wait` use
  `httpd_req_async_handler_begin()` and a short-lived task on both the MCP and REST surfaces (I10);
  the worker returns before the wait. An MCP `tools/call` is only deferred for those two tools.
- **HA reads are per-entity; the two listings are the on-demand exceptions.** Bound rows poll
  `GET /api/states/<entity>` only — never the full `/api/states` dump, which does not fit the 2 KB
  response buffer (I11). `ha_scenes` and `ha_entities` are the exceptions: one fixed,
  caller-input-free `POST /api/template` on demand (4 KB capture, ≤48 entries, D15), never on a
  timer. `ha_call` components are charset-validated; `ha_event` event names are `[a-z0-9_]+`.
- **Heavy work is gated by the heap guard, and the LED follows device state.** `screen_set`,
  `screen_edit`, `row_update`, the HA tools, `display_config` and (dev build) `/debug/screen.ppm` go through
  `cyd_heap_guard_admit()` and fail with `503 "insufficient memory (heap guard)"` instead of gambling
  on an allocation; reads are never gated. The guard is re-checked on the **decoded** MCP tool name,
  so a JSON escape cannot skip it. The LED is computed from WiFi/HA/prompt/agent state on a timer
  (no polling thread).
- **`/debug/*` is development-only, and only one blocking wait runs at a time.**
  `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS` (default `n`) compiles both debug routes out of a release
  image; `/debug/click` can answer an `ask`, so it must not ship. `ask`, `wait_for_answer` and
  `/api/events/wait` take a single atomic waiter slot and a second concurrent wait gets a `503`.
  `GET /health` is liveness only (`{ok,uptime}`); use the gated `device_status` for detail.
- **Tool names, row types, limits and partition sizes are one contract.** Change
  [`docs/MCP-API.md`](docs/MCP-API.md), the firmware and the tests together or not at all. The tool
  count (21) is one macro shared by `tools/list` and discovery; the row-type set is 12 and the
  `help section=rows` guide must stay inside the 4 KB tool-result buffer (a host test asserts it).
- **Request bodies carry `Content-Length`; chunked is refused by the stack.** esp_http_server answers
  any `Transfer-Encoding: chunked` request with `501` (`httpd_parse.c` has no chunk decoder), so a
  client that chunks above ~975 bytes cannot post a whole screen. That is why `screen_edit` exists:
  keep the official path small-bodied rather than adding a chunk decoder to the transport.

## Non-negotiable safety

- **Outbound actions stay on the configured HA endpoint.** A tap can only call a validated
  service/action named by the screen (or fire a fixed-name `ha_event`); there is no caller-chosen
  URL, host or header. The HA token and device token never appear in event data, alerts, policy
  values or logs.
- **Every route except the three public ones passes the bearer gate.** The public routes are
  `GET /health`, `GET /` (landing) and `GET /.well-known/mcp.json` (discovery), by
  [D14](docs/decisions/D14-intentional-public-routes.md). A new public route requires a superseding
  decision; a gated route registered outside the one gate is a security defect. `GET /mcp` is `405`,
  and the catch-all is gated (unauthenticated unknown paths are `401`).
- **The HA long-lived token and the device API token live only in NVS.** They never appear in the
  repo, a screen document, an event, a log line or an agent prompt. `ha_config_set` accepts the HA
  token but every read path returns only `hasToken`.
- **Nothing widens access implicitly.** A tool acts on exactly the entity/service the request names;
  there is no "admin" mode, no default entity, no convenience bypass. A refusal is explicit and
  structured.
- **Secrets never enter the repository or a prompt.** Provisioning is a serial console line the
  human types; placeholders in docs are `<ssid>`, `<ha-token>`, `<device-token>`.
- **Plain HTTP is a LAN decision, not an accident.** TLS is absent because there is no PSRAM (D07).
  Do not expose the device to the internet, and do not add a "temporary" open route to work around a
  client that will not speak HTTP.
</content>
