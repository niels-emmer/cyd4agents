# cyd4agents

**A self-contained display and touch surface that your AI agent drives over MCP — on a €15 ESP32 "CYD" board, with no laptop, server or daemon at runtime.**

[![CI](https://github.com/niels-emmer/cyd4agents/actions/workflows/ci.yml/badge.svg)](https://github.com/niels-emmer/cyd4agents/actions/workflows/ci.yml)
[![License: MIT](https://img.shields.io/badge/license-MIT-blue.svg)](LICENSE)

![The CYD showing a slate dashboard: an outside temperature, a Living-room thermostat row, a car status row with battery, range and charging, four scene buttons and a message from the agent](sim/reference/dashboard.png)

## What it is

A **CYD** — a _"Cheap Yellow Display"_, the Sunton **ESP32-2432S028R**: a 2.8″ 320×240 touchscreen, WiFi, and 4 MB of flash on one board — that runs its own **MCP server**. Your agent (Claude Code, OpenCode, Cursor, or anything that speaks MCP) pushes a declarative screen, a person taps, and the answer comes back to the agent **in the same call**. The same board also polls and controls **Home Assistant** on your network.

The device **is** the server. Nothing runs on a desktop, laptop or home server at runtime: no daemon to keep awake, no tab to keep open, no account. Power the board, point your agent at its IP, and it works. It even restores its last screen from flash before WiFi comes up — so it is a working dashboard even with no agent and no network.

**[Flash the firmware from your browser →](https://niels-emmer.github.io/cyd4agents/)** — plug in the board, open the page in Chrome or Edge, click install. No Docker, no `esptool`, no build.


You write no pixels and place no widgets. You tell your agent what to show ("living-room temperature, the kitchen light, and a Good night button") and the firmware owns every rectangle. A screen is a title plus up to **8 typed rows**; that is the whole model. The hero above is one screen holding every dashboard row — a status row, a thermostat, three live status cells, a four-button scene bar and a message card; the classic rows (`status`, `toggle`, `stepper`, `action`, `divider`) look like [this](sim/reference/default.png), and a generic Home Assistant `entity` row looks like [this](sim/reference/entity.png).

## What your agent can do with it

- **Draw and update a dashboard.** Up to 8 rows — live status values, action buttons, on/off toggles, −/+ steppers, a climate thermostat, up to three live status cells, a scene bar, generic Home Assistant entity rows, a countdown timer, a clock and a message card. Update one value in place with no flicker, or change a single row with `screen_edit` when sending the whole screen is impractical. Tap a message row for a detail sheet with the full text, sender and a UTC timestamp — the row itself is a two-line preview.
- **Turn any entity into a control.** An `entity` row takes a real entity id — light, switch, fan, cover, lock, media player, vacuum, scene, select or number — and a tap opens the right sheet: On/Off, Open/Stop/Close, Lock/Unlock, Play-Pause/Next/Previous, Start/Pause/Dock, Activate, one button per option, or a −/+ stepper. The poller keeps the live state and colour current. Every tap is queued off the render task, so the panel stays responsive even when Home Assistant is slow.
- **Set the temperature from the panel.** Tap a climate row for an on-device thermostat sheet: current and target temperature, −/+ steps clamped to the entity's range, then Apply calls `climate.set_temperature`.
- **Run scenes with one tap.** A scene bar shows up to four short-labelled buttons, each calling `scene.turn_on`; a failed call raises a brief on-screen toast.
- **Ask a question and get the tap.** Yes/no, or up to 4 choices, shown as a modal; the tap returns inside the same tool call. If the call runs out of time first, the question stays up for about 10 s so the agent can keep waiting for it, then clears itself.
- **Send an alert.** A banner that grabs attention, sticky until dismissed or auto-dismissing after a timeout — optionally scheduled with `at` (UTC epoch, up to 24 h ahead) so the device shows it later without the agent holding a call.
- **Start a timer on the panel.** A `timer` row counts down on its own; a tap opens Start / Pause / Reset, and when it reaches zero the device raises a "Timer done" alert and a `timer_done` event your agent can read. Timer state is RAM-only (a reboot returns it to idle).
- **Read taps and control events.** Every tap, toggle, step and answer lands in a durable event journal (newest 64, persisted across reboots and stamped with wall-clock time once SNTP has synced) that your agent reads from a cursor, or catches up on with `since`.
- **Let a tap wake your agent through Home Assistant.** An `ha_event` action fires a Home Assistant event (`POST /api/events/<name>`) when tapped, so an automation can react or notify an agent without anyone holding a call open.
- **Control Home Assistant.** Read any entity's state, call services, list and trigger scenes, and discover real entity ids by domain with `ha_entities`. Bound rows follow live state, so the panel stays current with no agent attached.
- **Switch theme and set brightness.** Three look-and-feel presets and a persisted backlight level.
- **Dim itself at night.** A persisted display policy (`display_config`) can dim the backlight during local quiet hours (e.g. 22:00–07:00) and switch between a day and a night theme preset by time — no agent needed; a pending question always shows at the normal brightness.
- **Tell the time.** A `clock` row shows local `HH:MM` (with an optional date line) from the device's SNTP clock and the policy's UTC offset, and `device_status` reports `time`/`synced`/`tzOffsetMin` so an agent can read the device clock.
- **Show presence and health.** A status strip can show "Claude · thinking…" and the local date-time next to the screen name, and the agent can read the device's IP, free memory, WiFi/HA state and any pending question. Tap the bottom-right WiFi/HA cluster for an on-device status sheet (SSID, IP, firmware, uptime, heap, HA status/URL, screen rev and pending prompt — never a token).

### Things you can say to your agent

- "Put a dashboard on the CYD: living-room temperature, the kitchen light as a toggle, and a Good night scene button."
- "Show the car battery and range, the three office scene buttons, and a note from marvin."
- "Let me set the bedroom thermostat from the CYD and put it back afterwards."
- "Ask me on the CYD whether to deploy to production — big Yes and No buttons."
- "Show a red alert that says the build failed, and leave it until I dismiss it."
- "Show the office scenes on the CYD and run whichever one I tap."
- "Switch the CYD to the paper theme and turn the brightness down to 40%."
- "Update the memory row on the CYD to 81% and make it red."
- "Read the last few taps off the CYD and tell me what I pressed."
- "Is the CYD online, and is Home Assistant connected?"

## Screenshots

| Ask | Alert |
|---|---|
| ![Ask modal: "Claude asks: Deploy to production?" with Yes, No and Cancel](sim/reference/modal.png) | ![An alert banner reading "Deploy failed / Check the build logs" over a Deploy button](sim/reference/alert.png) |
| A question and options block until you tap — the answer returns in the same tool call; a question nobody answers clears itself after about 10 s. | A banner over the current screen, with an unresolved-alert count in the status strip. |

| Paper | Contrast |
|---|---|
| ![The paper (light) theme showing the same ask modal on a white background](sim/reference/theme-paper.png) | ![The contrast theme: large type on black, with a WiFi-offline banner and bigger touch targets](sim/reference/theme-contrast.png) |
| A light theme for bright rooms. | Black background, larger type and bigger touch targets. |

| Dashboard | Thermostat |
|---|---|
| ![A dashboard with a status row, a climate row, a three-cell car status row, four scene buttons and a message card](sim/reference/dashboard.png) | ![Thermostat sheet with Now 21.5 °C, a 22 °C target, −/+ and Cancel/Apply](sim/reference/climate-modal.png) |
| Every dashboard row type on one screen; the message wraps to two lines, ellipsizes and opens on tap. | Tap a climate row to set the target; Apply calls `climate.set_temperature`. |

| Messages | Message detail |
|---|---|
| ![Two message rows in the contrast theme: marvin's truncated build note and Claude's short note, each with a tap arrow](sim/reference/message.png) | ![Message detail sheet: marvin, a UTC timestamp, the full text and an X close button](sim/reference/message-modal.png) |
| A message row is a one-glance preview from the agent; the text ellipsizes after two lines. | Tap the row for the full text and the device-stamped UTC timestamp; close with the X or a tap outside. |

| Clock | Timer |
|---|---|
| ![Two clock rows: Local with the date line Sat 26 Dec and 09:05, and Time with 09:05; the footer shows 26-Dec-26 09:05 am next to Desk](sim/reference/clock.png) | ![Two timer rows: Tea running at 3:15 in accent colour and Eggs idle at 3:00; the footer shows 26-Dec-26 09:05 am](sim/reference/timer.png) |
| A `clock` row shows local HH:MM (and an optional date line) from the device clock and the policy's UTC offset; the footer carries the same date-time. | A `timer` row counts down by itself; tap it for Start / Pause / Reset, and a "Timer done" alert plus a `timer_done` event fire at zero. |

| Entity rows | Entity sheet |
|---|---|
| ![A screen of generic Home Assistant entity rows: a light, a switch, a media player, a select, a number and a scene](sim/reference/entity.png) | ![A light entity sheet with On, Off and Cancel](sim/reference/entity-light-modal.png) |
| Any whitelisted Home Assistant domain as a row; the poller keeps the state and tone live. | One tap opens the domain's fixed controls; each button queues an HA call off the render task. |

| Device status | Scenes |
|---|---|
| ![Device status sheet listing SSID, Network (`cyd4agents` and IP), firmware, uptime, heap, HA URL, rev and prompt](sim/reference/status-modal.png) | ![Two scene bars with Work, Focus, Relax, Night and All on/off](sim/reference/scene-bar.png) |
| Tap the WiFi/HA cluster; no token is ever shown. | Up to four equal scene buttons, each a single tap. |

The default **slate** theme is the dashboard at the top of this page. These images are rendered from the firmware's own UI code, so they are the real layout.

## Set up on your CYD

You need the **original micro-USB Sunton ESP32-2432S028R** ("CYD"): ESP32, **4 MB flash**, **no PSRAM**, an **ILI9341** 320×240 panel and an XPT2046 touch controller. Some dual-USB "CYD2USB" boards ship a different panel and will show a white screen — see [`docs/DISPLAY-HARDWARE.md`](docs/DISPLAY-HARDWARE.md).

**Prerequisites**

- **Docker** — builds the firmware in the pinned `espressif/idf` image.
- **`esptool`** on the host — flashes over USB (`pipx install esptool`).
- **Node ≥ 22** — only to run the `npm run` shortcuts; the device has no runtime dependency on Node.
- A **2.4 GHz** WiFi network (the ESP32 has no 5 GHz radio), and the board on USB.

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
two steps — **Step 1 Flash**, then **Step 2 Configure** — and the setup form generates a device token,
writes your WiFi, Home Assistant and token values over the same cable, and when the board reboots
shows a connection card with the IP, the MCP URL, the token with a copy button, Claude Code and
`mcpServers` snippets and a QR code for the MCP URL. A new board needs no terminal at all.

Provisioning from the console is still fully supported — **one line at 115200 baud** (for example
with `screen` or `cu`). The values below are placeholders, never commit real ones:

```text
CYDPROV {"ssid":"<ssid>","password":"<passphrase>","ha_url":"http://homeassistant.local:8123","ha_token":"<ha-token>","device_token":"<device-token>"}
```

`CYDPROV` is the line the browser flasher's setup page sends: any subset of `ssid`, `password`,
`ha_url`, `ha_token` and `device_token`, so spaces in an SSID or passphrase are fine. It acknowledges
with `provisioned wifi=<0/1> ha=<0/1> token=<0/1>` and reboots; `CYDRESTART` reboots on demand. The
equivalent legacy lines, which do not allow spaces, still work:

```text
CYDWIFI <ssid> <password>
CYDHA http://homeassistant.local:8123 <ha-token>   # optional
CYDTOKEN <device-token>                            # optional; 16–64 chars, else one is generated
```

On the next boot the device prints where it is:

```text
joined "<ssid>" ip=<cyd-ip> http://<cyd-ip>/mcp
```

and, on first boot with no token set, prints a generated `api token: <32 hex chars>` once. **Write the IP and token down** — you will point your agent at them.

**Finding it again.** The device asks the router for the DHCP hostname `cyd4agents`, so its lease
usually shows that name. On a router that registers leases in local DNS, `cyd4agents.lan` resolves;
on any router, add a DHCP reservation for the device MAC **`78:1c:3c:2c:62:e4`** (printed on the
installer card) so the lease never moves. There is **no mDNS** in v1: if neither the name nor local
DNS works, the IP on the console is the fallback. See [D08](docs/decisions/D08-provision-over-serial-no-captive-portal-no-mdns.md).

The full walkthrough — toolchain details, offsets, the simulator and host tests — is in [`docs/DEVELOPMENT.md`](docs/DEVELOPMENT.md).

## Point your agent at it

The device speaks **MCP Streamable HTTP** (JSON-RPC 2.0) at:

```text
http://<cyd-ip>/mcp        Authorization: Bearer <device-token>
```

Two small public endpoints need no token: `http://<cyd-ip>/health` (liveness) and `http://<cyd-ip>/.well-known/mcp.json` (discovery — it names the MCP endpoint, protocol, auth, DHCP hostname and tool count before a client has a token).

Once connected, the **21 tools are listed automatically**, each with a real input schema, so a model can form valid calls without reading any docs. If it ever gets stuck — or an agent asks *what can I draw?* — the built-in **`help`** tool answers straight from the device: `help section=rows` returns the full 12-row-type table with each type's fields, limits and what a tap does. `screen_edit` changes one row without re-sending the whole screen.

**Claude Code**

```sh
claude mcp add --transport http cyd4agents http://<cyd-ip>/mcp \
  --header "Authorization: Bearer <device-token>"
```

**OpenCode** — in `opencode.json` (or `~/.config/opencode/opencode.json`):

```json
{
  "$schema": "https://opencode.ai/config.json",
  "mcp": {
    "cyd4agents": {
      "type": "remote",
      "url": "http://<cyd-ip>/mcp",
      "headers": { "Authorization": "Bearer <device-token>" },
      "enabled": true
    }
  }
}
```

**Cursor** — in `.cursor/mcp.json`:

```json
{
  "mcpServers": {
    "cyd4agents": {
      "url": "http://<cyd-ip>/mcp",
      "headers": { "Authorization": "Bearer <device-token>" }
    }
  }
}
```

**Stdio-only clients** — some clients want a local stdio server, and some refuse a plain-HTTP remote. Bridge with `mcp-remote` on the agent side, not on the device:

```sh
npx -y mcp-remote http://<cyd-ip>/mcp --header "Authorization: Bearer <device-token>"
```

The endpoint is plain HTTP and `GET /mcp` is `405` (there is no SSE stream), so a client that needs the device to stream events cannot use it directly. For **`ask`**, set the client's HTTP timeout to **≥ 30 s**, because the response is a normal POST body held while it waits for your tap.

A request body must carry `Content-Length`: the embedded HTTP server rejects **any** `Transfer-Encoding: chunked` request with `501` (it has no chunk decoder). Some clients switch to chunked at roughly 975 bytes, which would make a large `screen_set` fail — so there is a **`screen_edit`** tool for exactly that case. It changes the screen one small row at a time instead of re-posting the whole document:

```json
{"set":[{"id":"living","type":"status","label":"Living","value":"22.1","unit":"\u00b0C","tone":"ok"}]}
```

`screen_edit` takes `{title?, theme?, clear?, set?: [row], delete?: [id]}`, inserts or replaces rows by `id` (max 8, unique), deletes ids, and returns `{rev,changed,rows}`. A document that changes nothing does not bump `rev` or rewrite the stored screen. The same handler is `POST /api/screen/edit`.

Persistence is coalesced: a structural `screen_set`/`screen_edit` is written to flash before it returns, while a burst of value-only `row_update`s reaches flash at most once per second (the last value is never more than about a second behind, and a reboot restores it).

The complete wire contract — every tool, argument, limit, the screen JSON, the REST mirror and error shapes — is in [`docs/MCP-API.md`](docs/MCP-API.md).

## Home Assistant

Point the board at your Home Assistant once — over serial with `CYDHA <base-url> <ha-token>`, or at runtime with the `ha_config_set` tool (or `POST /api/ha/config`). Your HA must be reachable over **plain `http://` on `:8123`**; the token is stored on the device and is **write-only** (it is never returned or logged).

After that:

- **Bound rows stay live.** A status row with an `entity` polls it every 5 s; a toggle row shows its on/off state; a climate row follows the thermostat's current and target temperature and its range; entity-bound `multi_status` cells update too. No agent needed.
- **Taps call services.** Tapping a toggle or stepper calls the matching Home Assistant service; an action row can run a service or a scene, or fire a Home Assistant event (`ha_event`) for an automation to react to; a climate row opens the thermostat sheet, whose Apply calls `climate.set_temperature`; a scene-bar button calls `scene.turn_on`; an `entity` row opens a domain-appropriate sheet and every button calls one fixed service from a compile-time table.
- **Taps never freeze the panel.** A UI-initiated HA call is validated in place, queued to the HA worker and applied optimistically, so the render task keeps drawing while Home Assistant is slow or unreachable; a failed call raises a toast and the poller reconciles.
- **Entities and scenes are discoverable.** `ha_entities` lists every entity in one whitelisted domain (12 domains) and `ha_scenes` every scene, so your agent can build the screen without guessing ids; `ha_call` invokes any service.

Details and the full tool shapes are in [`docs/MCP-API.md`](docs/MCP-API.md#the-21-tools).

## Messages and timestamps

A `message` row is an agent's note on the panel: a sender plus a two-line text preview. Tap it to
open a detail sheet with the sender, a UTC timestamp and the full text (scrollable if it ever needs
to be), closed with the X icon or a tap on the backdrop.

The board has no battery-backed clock. Once WiFi has an IP, the firmware syncs UTC with SNTP
(`pool.ntp.org`, outbound UDP 123), and a note is stamped when its text is set or changed, or
re-stamped when an agent patches it. The timestamp travels with the stored screen, so a reboot keeps
it. Before the first sync — or on a board with no network — the sheet shows the sender and text
without a timestamp. Agent-supplied timestamps are not required; the device owns `ts`.

## Themes

Three runtime presets, chosen per screen with the `theme` field and remembered across reboots:

- **slate** (default) — a dark theme with cyan accents.
- **paper** — a light theme for bright rooms.
- **contrast** — black background, larger type and 44 px touch targets.

An agent cannot supply colours or coordinates; a theme is a preset name, never a list of styles.

## Honest limitations

- **LAN only, plain HTTP.** The board uses a bearer token but no TLS — it has no PSRAM to spare. Do not expose it to the internet; run it on a trusted network.
- **Updates are over USB.** There is no OTA partition; a new firmware is `npm run fw:build` then `npm run fw:flash`.
- **No mDNS.** Discovery is a DHCP hostname (`cyd4agents`, so `cyd4agents.lan` where the router provides local DNS) plus a DHCP reservation on MAC `78:1c:3c:2c:62:e4`; the IP is the fallback.
- **Text and a small set of built-in symbols.** There are no custom icons, images or free-text input yet.
- **No chunked request bodies.** The embedded HTTP server answers `Transfer-Encoding: chunked` with `501`, so a client that chunks large POSTs cannot send a whole screen; keep the body measurable (`Content-Length`) or use `screen_edit` one row at a time.
- **One screen, one question at a time.** A new screen replaces the last (last writer wins), and a new `ask` replaces a pending one.
- **Message timestamps need the network clock.** The board has no RTC: SNTP is how UTC time arrives. A note set before the clock syncs, or on an offline board, shows no timestamp; everything else about the message still works.
- **Timers and scheduled alerts are RAM-only.** A `timer` row returns to idle on reboot and a pending `alert {at}` is forgotten; the `clock`/footer time, quiet hours and day-night theme need SNTP (they do nothing until the clock syncs, and show `--:--`/blank before that).
- **The clock offset is fixed.** `tzOffsetMin` is a plain UTC offset (no DST rules); the default is 0 (UTC), so set it for your timezone (e.g. 60 for CET) and update it across DST.
- **Event history keeps the newest 64 events.** Journal writes are flushed every 500 ms off the renderer, so a power cut can lose up to the last ~500 ms of taps; older events fall off and are counted in `dropped`.

When something misbehaves, [`docs/DEBUGGING.md`](docs/DEBUGGING.md) maps symptoms to causes and fixes.

## How it works, contributing, license

The design in one line: **the device is the server.** It owns the screen model, the durable event history, the Home Assistant poller and the HTTP/MCP surface, so there is no host process at runtime. Why it is shaped that way, and how the parts fit, is in [`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md); milestone-by-milestone status is in [`docs/PLAN.md`](docs/PLAN.md).

Contributions are welcome — read [`CONTRIBUTING.md`](CONTRIBUTING.md) and [`AGENTS.md`](AGENTS.md) first; the numbered invariants in [`docs/INVARIANTS.md`](docs/INVARIANTS.md) must hold.

Released under the **MIT License** — see [`LICENSE`](LICENSE).
