# cyd4agents

**A self-contained display and touch surface that your AI agent drives over MCP — on a €15 ESP32 "CYD" board, with no laptop, server or daemon at runtime.**

[![CI](https://github.com/niels-emmer/cyd4agents/actions/workflows/ci.yml/badge.svg)](https://github.com/niels-emmer/cyd4agents/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

![The CYD showing a slate dashboard: an outside temperature, a Living-room thermostat row, a car status row with battery, range and charging, four scene buttons and a message from the agent](sim/reference/dashboard.png)

**[Flash the firmware from your browser →](https://niels-emmer.github.io/cyd4agents/)** — plug in the board, open the page in Chrome or Edge, click install. No Docker, no `esptool`, no build.

## What it is

A **CYD** — a _"Cheap Yellow Display"_, the Sunton **ESP32-2432S028R**: a 2.8″ 320×240 touchscreen, WiFi and 4 MB of flash on one board — that runs its own **MCP server**. Your agent (Claude Code, OpenCode, Cursor, or anything that speaks MCP) pushes a declarative screen, a person taps, and the answer comes back to the agent **in the same call**. The same board polls and controls **Home Assistant** on your network and can run as a clock, timer and dim display with no agent attached.

**Who it is for:** people building agent workflows who want a physical touchpoint (approve, choose, acknowledge, read status), Home Assistant homes that want a small wall/desk panel, and ESP32 tinkerers who want an MCP-native device. You need a CYD board, a 2.4 GHz WiFi network and an MCP client.

The device **is** the server. Nothing runs on a desktop, laptop or home server at runtime: no daemon to keep awake, no tab to keep open, no account. Power the board, point your agent at its IP, and it works. It even restores its last screen from flash before WiFi comes up — so it is a working dashboard even with no agent and no network.

You write no pixels and place no widgets. You tell your agent what to show ("living-room temperature, the kitchen light, and a Good night button") and the firmware owns every rectangle. A screen is a title plus up to **8 typed rows**; that is the whole model. The classic rows (`status`, `toggle`, `stepper`, `action`, `divider`) look like [this](sim/reference/default.png), and a generic Home Assistant `entity` row looks like [this](sim/reference/entity.png).

## What can it display?

Twelve row types; up to 8 per screen. Full fields, limits and tap behaviour are in
[`docs/MCP-API.md#rows`](docs/MCP-API.md#rows) — and on the device itself via `help section=rows`.

| Type | What it shows (key fields) | What a tap does |
|---|---|---|
| `status` | label + value with a tone dot (`unit?`, `entity?`) | emits an event; with `entity` the poller keeps the value live |
| `action` | button with an action (`ha`, `ha_scene`, `ha_event`, `event`, `none`) | runs the action, emits an event |
| `toggle` | on/off switch bound to an entity | calls Home Assistant (default `homeassistant.toggle`) |
| `stepper` | −/+ value with min/max/step, bound to an entity/service | calls the service with the new value |
| `divider` | a thin visual separator (no id, no fields) | nothing |
| `climate` | current + target temperature and range for a `climate.*` entity | opens the thermostat sheet; Apply calls `climate.set_temperature` |
| `multi_status` | up to 3 small polled cells (label, value/entity, `attr?`, `unit?`, `tone?`) | nothing |
| `scene_bar` | up to 4 short scene buttons | each calls `scene.turn_on` |
| `message` | sender + two-line text preview | opens a detail sheet: full text, sender, device-stamped UTC timestamp |
| `entity` | generic Home Assistant control (`light`, `switch`, `fan`, `cover`, `lock`, `media_player`, `vacuum`, `scene`, `select`, `input_select`, `number`, `input_number`) | opens a domain-appropriate sheet (On/Off, Open/Stop/Close, Lock/Unlock, play controls, options, stepper) |
| `timer` | countdown (`seconds` 1–86400) as `M:SS` / `H:MM:SS` | opens Start / Pause / Reset; at zero a "Timer done" alert and `timer_done` event fire |
| `clock` | local `HH:MM` from SNTP + the policy's UTC offset, with an optional date line | nothing |

The footer of every screen carries the connection dot, the local date-time (`dd-mmm-yy hh:mm am/pm`),
the screen title and the WiFi/HA/alert/presence cluster (tap it for the device status sheet).

## What your agent can do with it

- **Draw and update a dashboard.** Push up to 8 typed rows (table above); update one value in place with no flicker, or change a single row with `screen_edit` without re-sending the whole screen.
- **Ask a question and get the tap.** Yes/no, or up to 4 choices, shown as a modal; the tap returns inside the same tool call. If the call runs out of time, the question stays up for about 10 s so the agent can keep waiting, then clears itself.
- **Send alerts, now or later.** A banner that grabs attention, sticky until dismissed or auto-dismissing after a timeout — optionally scheduled with `at` (UTC epoch, up to 24 h ahead).
- **Start a timer and keep time.** A `timer` row counts down on its own (Start / Pause / Reset on tap) and completion raises an alert plus a `timer_done` event; a `clock` row shows local time and date from the device's SNTP clock.
- **Read taps and control events.** Every tap, toggle, step, answer and timer completion lands in a durable event journal (newest 64, persisted across reboots, stamped with wall-clock time once SNTP has synced) read from a cursor or caught up on with `since`.
- **Control Home Assistant.** Read any entity's state, call services, list scenes and entities, and let bound rows follow live state with no agent attached. An `action` row with `kind:"ha_event"` fires a Home Assistant event on tap, so an automation can react or wake an agent without one holding a call open.
- **Dim itself at night and switch theme.** Three presets (slate, paper, contrast), a persisted backlight level, and a persisted display policy for local quiet hours (e.g. 22:00–07:00) and a day/night theme schedule — no agent needed; a pending question always shows at the normal brightness.
- **Show presence and health.** A status strip can show "Claude · thinking…" and the local date-time; the agent can read the device's IP, free memory, WiFi/HA state, clock sync, screen revision and any pending question. Tap the WiFi/HA cluster for the on-device status sheet (never shows a token).

### Things you can say to your agent

- "Put a dashboard on the CYD: living-room temperature, the kitchen light as a toggle, and a Good night scene button."
- "Ask me on the CYD whether to deploy to production — big Yes and No buttons."
- "Show a red alert that says the build failed, and leave it until I dismiss it."
- "Start a 10-minute tea timer on the CYD and tell me when it's done."
- "Show the clock and date on the CYD and dim it after 22:00."
- "Read the last few taps off the CYD and tell me what I pressed."
- "Switch the CYD to the paper theme and turn the brightness down to 40%."
- "Is the CYD online, and is Home Assistant connected?"

## Screenshots

| Ask | Dashboard |
|---|---|
| ![Ask modal: "Claude asks: Deploy to production?" with Yes, No and Cancel](sim/reference/modal.png) | ![A dashboard with a status row, a climate row, a three-cell car status row, four scene buttons and a message card](sim/reference/dashboard.png) |
| A question and options block until you tap — the answer returns in the same tool call. | A typical dashboard screen; tap the message for the full text and timestamp. |

| Clock | Timer |
|---|---|
| ![Two clock rows: Local with the date line Sat 26 Dec and 09:05, and Time with 09:05; the footer shows 26-Dec-26 09:05 am next to Desk](sim/reference/clock.png) | ![Two timer rows: Tea running at 3:15 and Eggs idle at 3:00; the footer shows 26-Dec-26 09:05 am](sim/reference/timer.png) |
| Local time and date from SNTP + the policy's UTC offset; the footer carries the same date-time. | A countdown row; tap it for Start / Pause / Reset. |

Every screenshot is rendered from the firmware's own UI code by the host simulator (`npm run
sim:check` diffs them in CI). **[All screenshots →](docs/SCREENSHOTS.md)** (themes, alert, message
detail, entity sheets, thermostat, timer sheet, status sheet, dense screens).

## Quick start: set up on your CYD

You need the **original micro-USB Sunton ESP32-2432S028R** ("CYD"): ESP32, **4 MB flash**, **no PSRAM**, an **ILI9341** 320×240 panel and an XPT2046 touch controller. Some dual-USB "CYD2USB" boards ship a different panel and will show a white screen — see [`docs/DISPLAY-HARDWARE.md`](docs/DISPLAY-HARDWARE.md). A wider field guide to the board (pin map, flash layout, web flasher, DRAM budget, symptom→cause) is [`docs/CYD-HARDWARE.md`](docs/CYD-HARDWARE.md).

**Prerequisites** (build-from-source path): **Docker** (builds the firmware in the pinned `espressif/idf` image), **`esptool`** on the host (`pipx install esptool`), **Node ≥ 22** only to run the `npm` shortcuts, a **2.4 GHz** WiFi network and the board on USB.

**Quick start**

```sh
git clone https://github.com/niels-emmer/cyd4agents.git
cd cyd4agents
npm run fw:build          # Docker build -> firmware/build/cyd4agents.bin
npm run fw:flash          # host esptool; autodetects /dev/cu.usbserial-*
# or: npm run fw:flash -- /dev/cu.usbserial-1420
```

**Prefer not to build?** The [browser flasher](https://niels-emmer.github.io/cyd4agents/) writes the
same firmware over USB from Chrome or Edge — no Docker and no `esptool`. It opens on the whole job in
two steps — **Step 1 Flash**, then **Step 2 Configure** — generates a device token, writes your
WiFi, Home Assistant and token values over the same cable, and shows a connection card with the IP,
the MCP URL, the token, agent snippets and a QR code. A new board needs no terminal at all.

**Provision** over the serial console at 115200 baud with one JSON line (the same line the browser
flasher sends; any subset, spaces allowed). Write the printed IP and token down — you will point
your agent at them:

```text
CYDPROV {"ssid":"<ssid>","password":"<passphrase>","ha_url":"http://homeassistant.local:8123","ha_token":"<ha-token>","device_token":"<device-token>"}
```

On the next boot the device prints `joined "<ssid>" ip=<cyd-ip> http://<cyd-ip>/mcp` (and a generated
token once if you did not set one). The board announces the DHCP hostname `cyd4agents`; add a
reservation for MAC `78:1c:3c:2c:62:e4` so the lease never moves. There is no mDNS in v1.

Legacy lines, re-provisioning, the full console flow, toolchain details, offsets and troubleshooting
are in [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md#provision) (build/flash:
[`#build-the-firmware`](docs/DEVELOPMENT.md#build-the-firmware)). Flashing or running problems go to
[`docs/DEBUGGING.md`](docs/DEBUGGING.md).

## Configuration

No environment variables and no config file: everything lives in the device's NVS (or the screen
document). Configure over the serial console or the same MCP/REST surface your agent uses:

| What | How | Where |
|---|---|---|
| WiFi, device token, Home Assistant URL/token | serial `CYDPROV` (or legacy `CYDWIFI`/`CYDHA`/`CYDTOKEN`) | NVS |
| Home Assistant at runtime | `ha_config_set` / `POST /api/ha/config` (token is write-only) | NVS |
| Quiet hours, fixed UTC offset, day/night theme schedule | `display_config` / `GET`/`POST /api/display` | NVS |
| Backlight brightness | `set_brightness` / `POST /api/brightness` | NVS |
| The screen itself | `screen_set` / `screen_edit` / `row_update` (or `/api/screen*`) | SPIFFS cache |

Limits, defaults and error shapes: [`docs/MCP-API.md`](docs/MCP-API.md). Device-side and network
threat model: [`SECURITY.md`](SECURITY.md) and [`docs/threat-models/device.md`](docs/threat-models/device.md).

## Usage: point your agent at it

The device speaks **MCP Streamable HTTP** (JSON-RPC 2.0, stateless) at:

```text
http://<cyd-ip>/mcp        Authorization: Bearer <device-token>
```

`GET /health` (liveness) and `GET /.well-known/mcp.json` (discovery: protocol, auth, hostname, tool
count) are the only public routes. Once connected, the **21 tools are listed automatically**, each
with a real input schema, so a model can call them without reading docs. If it gets stuck — or asks
*what can I draw?* — the built-in **`help`** tool answers from the device (`help section=rows` is the
full 12-row-type table).

```sh
claude mcp add --transport http cyd4agents http://<cyd-ip>/mcp \
  --header "Authorization: Bearer <device-token>"
```

OpenCode, Cursor and `mcp-remote` snippets, timeout guidance (≥ 30 s for `ask`) and the chunked-body /
`screen_edit` workaround are in [`docs/MCP-API.md#client-notes`](docs/MCP-API.md#client-notes). The
complete wire contract — every tool, argument, limit, screen JSON, REST mirror and error shape — is
[`docs/MCP-API.md`](docs/MCP-API.md).

## Home Assistant

Point the board at Home Assistant once — `CYDHA` over serial, or `ha_config_set` / `POST
/api/ha/config` at runtime. It must be reachable over **plain `http://` on `:8123`**; the token is
stored on the device and is **write-only**.

- **Bound rows stay live.** A status/toggle/climate/`entity` row or an entity-bound `multi_status` cell polls its entity every 5 s. No agent needed.
- **Taps call services.** Toggles, steppers, climate Apply, scene buttons and entity-sheet controls each call one fixed service; an action row can also fire an HA event (`ha_event`). Calls are queued off the render task, so the panel never freezes on a slow HA.
- **Discovery.** `ha_entities` lists every entity in one whitelisted domain and `ha_scenes` every scene, so your agent can build a screen without guessing ids; `ha_call` invokes any service.

Full tool shapes and limits: [`docs/MCP-API.md#home-assistant`](docs/MCP-API.md#home-assistant).

## Messages and timestamps

A `message` row is an agent's note on the panel: a sender plus a two-line preview. Tap it for a
detail sheet with the sender, a UTC timestamp and the full text (closed with the X or a backdrop tap).
The board has no battery-backed clock: once WiFi has an IP the firmware syncs UTC with SNTP
(`pool.ntp.org`), stamps a note when its text is set/changed (or patched), and keeps the timestamp
across reboots. Before the first sync — or on an offline board — no timestamp is shown.

## Themes

Three runtime presets chosen per screen with the `theme` field and remembered across reboots:
**slate** (default, dark with cyan accents), **paper** (light) and **contrast** (black, larger type,
44 px touch targets). An agent cannot supply colours or coordinates; a theme is a preset name.

## Honest limitations

- **LAN only, plain HTTP.** The board uses a bearer token but no TLS (no PSRAM to spare). Do not expose it to the internet; run it on a trusted network.
- **Updates are over USB.** There is no OTA partition; a new firmware is `npm run fw:build` then `npm run fw:flash` (or the browser flasher).
- **No mDNS.** Discovery is the DHCP hostname `cyd4agents` (plus a reservation) and the IP on the console.
- **Text and a small set of built-in symbols.** No custom icons, images or free-text input.
- **No chunked request bodies.** The embedded HTTP server answers `Transfer-Encoding: chunked` with `501`; keep the body measurable (`Content-Length`) or use `screen_edit` one row at a time.
- **One screen, one question at a time.** A new screen replaces the last; a new `ask` replaces a pending one.
- **Timers and scheduled alerts are RAM-only.** A `timer` returns to idle on reboot and a pending `alert {at}` is forgotten.
- **The clock needs the network.** Clock/footer time, quiet hours and day/night themes need SNTP and stay placeholder (`--:--` / blank) until it syncs; `tzOffsetMin` is a fixed offset (no DST rules).
- **Event history keeps the newest 64 events** (flushed every 500 ms off the renderer, so a power cut can lose up to the last ~500 ms of taps).

When something misbehaves, [`docs/DEBUGGING.md`](docs/DEBUGGING.md) maps symptoms to causes and fixes.

## Repository structure

```text
firmware/            ESP-IDF project: main/ (model, events, ui, net, display, store, status, time)
sim/                 Host LVGL simulator, 27 fixtures and the visual reference PNGs (CI gate)
tests/               Host tests (clang, no board) and the ESP-IDF/FreeRTOS test stubs
scripts/             fw-build.sh, fw-flash.sh, fw-test.sh, sim-*.sh, check-secrets.sh, check-docs.py, check-readme.sh
docs/                Agent contract and governance: MCP-API, ARCHITECTURE, INVARIANTS, PLAN, DECISIONS,
                     DEBUGGING, DEVELOPMENT, SECURITY model, SCREENSHOTS; flasher/ is the GitHub Pages site
AGENTS.md            Architecture in one paragraph, conventions, safety, routing into docs/
CONTRIBUTING.md      Verification gate and working agreement     CHANGELOG.md   Release history
SECURITY.md          Security policy and accepted risks          CODE_OF_CONDUCT.md
```

## Scripts

| Command | What it does |
|---|---|
| `npm run fw:build` | Build the firmware in the pinned `espressif/idf` Docker image → `firmware/build/cyd4agents.bin` |
| `npm run fw:flash` | Flash bootloader, partition table and app over USB with host `esptool` |
| `npm run fw:test` | Host tests of the pure modules and simulator fixtures (`clang`, no board) |
| `npm run sim` | Render a simulator fixture to PNG |
| `npm run sim:check` | Render every fixture and pixel-diff against the committed references |
| `npm run check:secrets` | Scan tracked files for credentials and tokens |
| `npm run check:docs` | Check local Markdown links, heading anchors and the decision index |
| `npm run check:readme` | Structural check of this README (sections, links, script coverage) |

## Testing

`npm run fw:test` runs 20 host test binaries (model/JSON, event ring + journal, timer, action,
display policy, clock, HA parsing/queue, MCP dispatcher, UI logic, entity rules, provisioning, …);
`npm run sim:check` renders 27 simulator fixtures and compares them with the committed references;
`npm run check:docs` and `npm run check:secrets` guard the docs tree and scan for secrets. CI runs
all four on every push and PR (the Docker firmware build is on-demand). What each suite covers is in
[`docs/DEVELOPMENT.md#host-module-tests`](docs/DEVELOPMENT.md#host-module-tests).

## How it works, contributing, license

The design in one line: **the device is the server.** It owns the screen model, the durable event
history, the display policy, the Home Assistant poller and the HTTP/MCP surface, so there is no host
process at runtime. Why it is shaped that way, and how the parts fit, is in
[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md); milestone-by-milestone status is in
[`docs/PLAN.md`](docs/PLAN.md) and release notes in [`CHANGELOG.md`](CHANGELOG.md).

Contributions are welcome — read [`CONTRIBUTING.md`](CONTRIBUTING.md) and [`AGENTS.md`](AGENTS.md)
first; the numbered invariants in [`docs/INVARIANTS.md`](docs/INVARIANTS.md) must hold.

Released under the **MIT License** — see [`LICENSE`](LICENSE).

## Credits

Built on the work of others, with thanks:

- **[ESP-IDF](https://github.com/espressif/esp-idf)** (Apache-2.0) — the Espressif IoT framework the firmware runs on.
- **[LVGL](https://lvgl.io/)** 9.6 (MIT) and the bundled **Montserrat** fonts (SIL Open Font License) — the UI renderer and type.
- **[esp-web-tools](https://github.com/esphome/esp-web-tools)** (Apache-2.0) and **[qrcode-generator](https://github.com/kazuhikoarase/qrcode-generator)** (MIT) — the vendored browser-installer and QR pieces of the flasher.
- **[Home Assistant](https://www.home-assistant.io/)** — the REST API the panel proxies, and the automation bus `ha_event` fires into.
- The prior **cyd-macropad** project, whose display, touch and LVGL port were reused here with the host daemon removed.

Exact pins, licenses and reasons are in [`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md).
