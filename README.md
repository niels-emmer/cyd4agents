# cyd4agents

> A self-contained **agent display and touch surface** on a CYD (ESP32-2432S028R) that serves its own MCP endpoint — an agent pushes a screen, a human taps an answer, and the same board controls Home Assistant. No host process, no daemon, no server at runtime.

**Status: v3 integration — firmware accepted on hardware, 18 MCP tools, M10 interface polish.**
Three finished branches (all-HA-scenes, state-driven LED / WiFi recovery / heap guard, and the M10
theme presets and polished UI) were merged on top of the v2 integration. `ha_scenes` now lists every
Home Assistant scene; the LED follows device state; heavy operations refuse gracefully under a heap
guard; and the panel has three runtime theme presets (`slate` default, `paper`, `contrast`). The
firmware builds, flashes, joins WiFi, serves MCP + REST, renders screens and themes, answers `ask`,
runs alerts/events, restores the screen from a two-slot cache, and passes the host tests and
simulator. Image size and the ten-point audit are recorded in [`docs/AUDIT.md`](docs/AUDIT.md).

Known gaps, stated honestly: the **event ring is RAM-only** by design, and the panel renders an ASCII
`-` (not an em dash) for an offline/unknown value because the baked fonts lack the em dash. Home
Assistant is configured on the accepted reference unit and the M5 checks have been exercised there.

## Documentation

Two audiences, two entry points, deliberately:

- **`README.md` (this file) is the human manual.** What it is, how to build, flash, provision and use
  it, the full [Agent API](#agent-api), where to look when it breaks. It is sufficient to go from a
  clone to a working device and a configured MCP client.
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
  stateless. **18 tools** for screens, alerts, questions, events, Home Assistant, device health and
  a built-in `help` guide. A thin REST mirror under `/api/*` serves humans, `curl` and scripts.
- **Self-describing tools.** `tools/list` returns a rich description and a real input schema for
  every tool — including the whole screen document (`title` + typed `rows[]`) and `ask.options` —
  so a model can form valid calls without reading this file.
- **Public discovery.** `GET /.well-known/mcp.json` names the MCP endpoint, protocol, auth and tool
  count before a client has a token; `GET /` is a small landing page for a human. These three public
  routes (`/health`, `/`, discovery) are deliberate ([D14](docs/decisions/D14-intentional-public-routes.md)).
- **Declarative screens, not pixels.** A screen is a title, an optional `theme` and up to 8 typed
  rows (`status`, `action`, `toggle`, `stepper`, `divider`). `row_update` patches one value in place
  with no flicker; `screen_set` replaces the screen and bumps a monotonic revision. The title bar is
  an opt-in compile-time option (`CYD_UI_TITLE_BAR` in `firmware/main/include/ui.h`, off by default).
- **A polished, themeable panel.** Three runtime presets select at `screen_set` time: **slate**
  (default, dark), **paper** (light) and **contrast** (black, larger type and 44 px targets). Rows use
  LVGL's built-in symbol glyphs (no bitmaps), a status strip shows WiFi/HA/alert/presence, and the
  ask modal and alert banner animate. `theme` is a preset name, never a colour.
- **A human answer inside the tool call.** `ask` shows a modal with options and blocks (async, ≤ 25 s
  per call) until the human taps. `wait_for_answer` continues a pending prompt. `alert` is a banner
  that demands attention. Every tap also lands in a 16-entry `events_get` ring.
- **Home Assistant on the LAN.** Bound rows poll `GET /api/states/<entity>` every 5 s; taps call
  `POST /api/services/<domain>/<service>`. `ha_states` returns a fixed attribute subset and can read
  any entity directly; `ha_scenes` lists **every** scene on demand through one fixed, caller-input-free
  template; `ha_config_get`/`ha_config_set` configure the endpoint at runtime while the token stays
  **write-only**. The HA long-lived token lives in NVS.
- **It works with nothing attached.** The cached screen is restored from a two-slot SPIFFS store and
  rendered before the network starts. No agent, no WiFi, no host: the panel is still a dashboard.
- **No PSRAM, no problem — by design.** Partial draw buffers only (≤ 15 KB), fixed-array model,
  in-place JSON, one bounded transient response buffer (16 KB, [D13](docs/decisions/D13-bounded-transient-allocations.md)).
  Deleting the prior host-facing WebSocket protocol frees ~27 KB of DRAM for the server.
- **Plain HTTP on a trusted LAN, with a token.** TLS is deliberately absent (no PSRAM; see
  [`SECURITY.md`](SECURITY.md)). Every route except the three public ones requires
  `Authorization: Bearer <device-token>`; the compare is constant-time.

## Tech stack

| Layer | What |
|---|---|
| Device | ESP32 (4 MB flash, **no PSRAM**), ILI9341 320×240 landscape over HSPI, XPT2046 touch over VSPI, CH340 USB-serial |
| Firmware | C, **ESP-IDF 6.2**, LVGL 9.6, `esp_http_server`, `esp_http_client`, SPIFFS, NVS |
| Protocol | MCP Streamable HTTP (JSON-RPC 2.0, stateless, no SSE) + REST mirror, plain HTTP + bearer |
| Provisioning | Serial console lines at 115200 → NVS (`CYDWIFI`, `CYDHA`, `CYDTOKEN`), or `ha_config_set` at runtime |
| Build | Docker image `espressif/idf:release-v6.2`; `esptool` on the host for flashing |
| Tooling | Node (≥ 22) **build/flash/test/simulate only** — no runtime dependency; the build scripts are POSIX `sh` |
| Tests | Host `clang` tests of the pure modules + a host LVGL simulator with pixel-diff references |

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
tests and the simulator, **`curl`** for the simulator build, a CYD on USB, and a **2.4 GHz** WiFi
network.

```sh
git clone https://github.com/niels-emmer/cyd4agents.git
cd cyd4agents
npm run fw:build          # Docker: espressif/idf:release-v6.2 -> firmware/build/cyd4agents.bin
npm run fw:flash          # host: esptool, autodetects /dev/cu.usbserial-*
npm run fw:test           # host: clang tests of the pure modules (no board)
npm run sim:check         # host: render fixtures and diff against committed references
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

Verify with `curl`. These calls are the definition of "it works":

```sh
curl http://<ip>/health
# {"fw":"0.1.0","ip":"192.168.101.220","heap":79120,"wifi":true,"uptime":93}

curl -s http://<ip>/.well-known/mcp.json
# {"name":"cyd4agents","mcp":"/mcp","protocol":"2025-06-18","auth":"bearer","health":"/health","tools":18}

curl -s http://<ip>/api/device -H "Authorization: Bearer <device-token>"
# {"fw":"0.1.0","ip":"192.168.101.220","heap":79120,"freeBlock":57344,"wifi":true,"ha":false,"rev":7,"pendingPrompt":null}

curl -s -X POST http://<ip>/mcp -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' \
  -d '{"jsonrpc":"2.0","id":1,"method":"tools/list"}'
# {"jsonrpc":"2.0","id":1,"result":{"tools":[ ... 18 tools ... ]}}
```

`wifi` and `ha` are JSON booleans in the firmware, not `"up"`/`"down"` strings.

Push a screen (the full schema is in [Screen document](#screen-document)):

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

There is no config file and no environment for the running product. WiFi and the device token are
written to NVS over the serial console, once. The Home Assistant endpoint can be written over serial
or at runtime.

| Setting | How | Default | Notes |
|---|---|---|---|
| WiFi | `CYDWIFI <ssid> <password>` over serial | — | 2.4 GHz only; WPA2 or mixed mode |
| Home Assistant | `CYDHA <base-url> <ha-token>` over serial, or `ha_config_set` / `POST /api/ha/config` | `http://homeassistant.local:8123` | Must be plain HTTP on the LAN; token is stored in NVS and never returned |
| Device API token | `CYDTOKEN <device-token>` over serial | generated (32 hex chars) and printed once at first boot | 16..64 chars when set explicitly; bearer for every route except the three public ones |
| Backlight | `set_brightness` / `POST /api/brightness` | 100 % | **Persisted in NVS**; restored at boot |

Build-time pins (not runtime configuration) are in [`docs/THIRD_PARTY.md`](docs/THIRD_PARTY.md). The
device has **no mDNS** in v1 (D08): use a DHCP reservation so `http://<ip>/mcp` is stable.

## Agent API

The complete, copy-pasteable surface. The normative wire contract (every field, limit and error
shape) is [`docs/MCP-API.md`](docs/MCP-API.md); this section is the practical reference.

### Auth and discovery

```sh
# Public: no token
curl -s http://<ip>/health
curl -s http://<ip>/.well-known/mcp.json
curl -s http://<ip>/                     # landing page

# Everything else
curl -s http://<ip>/api/device -H "Authorization: Bearer <device-token>"
```

`GET /.well-known/mcp.json` returns:

```json
{"name":"cyd4agents","mcp":"/mcp","protocol":"2025-06-18","auth":"bearer","health":"/health","tools":18}
```

The device token is provisioned with `CYDTOKEN` and lives only in NVS. The HA long-lived token is
write-only: `ha_config_get` returns `hasToken`, never the token.

### MCP transport

| Property | Value |
|---|---|
| Endpoint | `POST http://<ip>/mcp` |
| Envelope | JSON-RPC 2.0 (`id` echoed; a notification gets `202`) |
| Protocol | `2025-06-18` |
| Session / streaming | none; stateless, no SSE (`GET /mcp` is `405`) |
| Body limit | 4096 bytes |
| Auth | `Authorization: Bearer <device-token>` |

Methods: `initialize`, `notifications/initialized`, `ping`, `tools/list`, `tools/call`; anything else
is `-32601`.

### All 18 tools

| Group | Tool | Arguments | Result |
|---|---|---|---|
| Screen | `screen_get` | — | `{rev,title,theme,rows[]}` |
| | `screen_set` | `{screen:{title?,theme?,rows[]}}` | `{rev}` |
| | `row_update` | `{id,value?,on?,tone?,label?}` | `{rev}` |
| Attention | `alert` | `{agent?,title,body?,tone?,sticky?,timeoutMs?}` | `{id}` |
| | `dismiss` | `{id}` | `{ok}` |
| Ask | `ask` | `{agent?,question,options[{id,label,tone?}],timeoutMs?,urgent?}` | `{promptId,option}` \| `{promptId,timeout:true}` \| `{promptId,replaced:true}` |
| | `wait_for_answer` | `{promptId,timeoutMs?}` | same union; tool error if no longer pending |
| | `cancel_prompt` | `{promptId}` | `{ok}` |
| Observe | `events_get` | `{afterSeq}` | `{events[],nextSeq,dropped}` |
| | `presence` | `{agent,state,detail?}` | `{ok}` |
| Home Assistant | `ha_states` | `{entity?,domain?}` | `[{entity,state,attrs}]` |
| | `ha_call` | `{domain,service,entity_id?,data?}` | `{ok}` |
| | `ha_scenes` | — | `[{entity,name}]` |
| | `ha_config_get` | — | `{url,configured,hasToken}` |
| | `ha_config_set` | `{url?,token?}` | `{url,configured,hasToken}` |
| System | `device_status` | — | `{fw,ip,heap,freeBlock,wifi,ha,rev,pendingPrompt}` |
| | `set_brightness` | `{percent}` | `{ok}` |
| Meta | `help` | `{section?}` | `{section,guide}` |

Tool-level failures return HTTP `200` with `isError:true` and
`{"error":"...","detail":"..."}` in `content[0].text`. Protocol errors use the JSON-RPC `error`
object (`-32700`, `-32600`, `-32601`, `-32602`, `-32603`).

### Tool details

- **`screen_get`** — no arguments. Returns the current document plus `rev` and `theme`.
- **`screen_set`** — `{screen}` replaces the whole screen. Up to 8 rows; id slug
  `[a-z0-9][a-z0-9-]{0,31}`, unique; `title` ≤ 32, `label`/`value` ≤ 24. `theme` is `slate`
  (default), `paper` or `contrast`, applied and persisted with the screen. Returns `{rev}`. See
  [Screen document](#screen-document).
- **`row_update`** — patches `value` (string or number), `on` (bool), `tone`
  (`ok|warn|err|muted`) and/or `label` in place. Cannot change type/entity/range/action. Returns
  `{rev}`.
- **`alert`** — banner over the screen. `title` required (≤ 48), `body` ≤ 96, `tone` default `warn`,
  `sticky` default false, `timeoutMs` 1000–60000 (default 6000). Returns the integer `{id}`.
- **`dismiss`** — `{id}`. `{ok:false}` for an unknown id.
- **`ask`** — 1–4 options, each `{id ≤16, label ≤24, tone?}`; `question` ≤ 128; `timeoutMs` 1–25000
  (default 25000); `urgent` escalates the LED. The answer arrives in the same call. On timeout the
  prompt stays for a 10 s grace: call `wait_for_answer` within it; with no waiter it auto-dismisses
  (`prompt_expired`) and the screen returns.
- **`wait_for_answer`** — `{promptId, timeoutMs?}`. Same result union as `ask`; a tool error means
  the prompt is no longer pending.
- **`cancel_prompt`** — `{promptId}`. `{ok:false}` if it was not pending.
- **`events_get`** — `{afterSeq}`; returns `{events:[{seq,ts,row,kind,data}],nextSeq,dropped}`.
  Kinds: `tap`, `step`, `toggle`, `answer`, `cancelled`, `replaced`, `user_call`. Ring 16; overflow
  drops the oldest and counts `dropped`.
- **`presence`** — `{agent, state:thinking|idle|error, detail?}` shows in the status strip; refresh
  within 60 s.
- **`ha_states`** — `entity` reads any entity directly; `domain` filters the screen's bound rows;
  neither returns every bound entity. `attrs` is the fixed subset `friendly_name`,
  `unit_of_measurement`, `current_temperature`, `brightness`, `temperature`. `503` if unconfigured.
- **`ha_call`** — `{domain,service,entity_id?,data?}`; `domain`/`service` match `[a-z0-9_]+`,
  `entity_id` `[a-z0-9_.]+`. `{ok}`; `500` on transport failure, `503` if unconfigured.
- **`ha_scenes`** — lists **all** Home Assistant scenes as `[{entity,name}]`, read on demand through
  one fixed, caller-input-free template (≤ 48 scenes); `503` if HA is unconfigured or unreachable.
- **`ha_config_get`** — `{url,configured,hasToken}`; never the token.
- **`ha_config_set`** — `{url?,token?}`; plain `http://` only; writes the same NVS keys as `CYDHA`;
  returns the get shape; `400` with a reason on invalid input. Changing `url` while a token is stored
  requires the token in the same call (a stored token is never sent to a new host). Only call when the
  human asked.
- **`device_status`** — firmware, IP, free heap, largest free block, WiFi/HA booleans, screen `rev`,
  and `pendingPrompt` (`null` or `{id}`).
- **`set_brightness`** — `{percent}` 0–100, persisted in NVS across reboot.
- **`help`** — `{section?}` where section is `screen|rows|actions|tools|client|auth|all`; returns a
  compact guide from the device itself.

### JSON-RPC examples

**`screen_set`** — show a status row and a button:

```sh
curl -s -X POST http://<ip>/mcp -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' -d '{
  "jsonrpc":"2.0","id":10,"method":"tools/call","params":{"name":"screen_set","arguments":{
    "screen":{"title":"Home","rows":[
      {"id":"living","type":"status","label":"Living","value":"21.5","unit":"°C","tone":"ok"},
      {"id":"scene","type":"action","label":"Good night","action":{"kind":"ha_scene","entity":"scene.good_night"}}
    ]}}}}'
# {"jsonrpc":"2.0","id":10,"result":{"content":[{"type":"text","text":"{\"rev\":8}"}],"isError":false}}
```

**`ask`** — block until the human taps (client timeout ≥ 30 s):

```sh
curl -s -X POST http://<ip>/mcp -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' --max-time 30 -d '{
  "jsonrpc":"2.0","id":11,"method":"tools/call","params":{"name":"ask","arguments":{
    "agent":"Claude","question":"Deploy to production?","urgent":true,
    "options":[{"id":"yes","label":"Yes","tone":"ok"},{"id":"no","label":"No","tone":"err"}]}}}'
# {"result":{"content":[{"type":"text","text":"{\"promptId\":7,\"option\":\"yes\"}"}],"isError":false}}
```

**`events_get`** — follow taps from a cursor:

```sh
curl -s -X POST http://<ip>/mcp -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' -d '{
  "jsonrpc":"2.0","id":12,"method":"tools/call","params":{"name":"events_get","arguments":{"afterSeq":0}}}'
# {"result":{"content":[{"type":"text","text":"{\"events\":[{\"seq\":41,\"ts\":912340,\"row\":\"scene\",\"kind\":\"tap\",\"data\":\"\"}],\"nextSeq\":42,\"dropped\":0}"}],"isError":false}}
```

**`ha_call`** — toggle a light:

```sh
curl -s -X POST http://<ip>/mcp -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' -d '{
  "jsonrpc":"2.0","id":13,"method":"tools/call","params":{"name":"ha_call","arguments":{
    "domain":"light","service":"toggle","entity_id":"light.kitchen"}}}'
# {"result":{"content":[{"type":"text","text":"{\"ok\":true}"}],"isError":false}}
```

**`ha_config_set`** — configure HA at runtime (the token is never echoed):

```sh
curl -s -X POST http://<ip>/mcp -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' -d '{
  "jsonrpc":"2.0","id":14,"method":"tools/call","params":{"name":"ha_config_set","arguments":{
    "url":"http://homeassistant.local:8123","token":"<ha-token>"}}}'
# {"result":{"content":[{"type":"text","text":"{\"url\":\"http://homeassistant.local:8123\",\"configured\":true,\"hasToken\":true}"}],"isError":false}}
```

**`help`** — ask the device how to drive it:

```sh
curl -s -X POST http://<ip>/mcp -H "Authorization: Bearer <device-token>" \
  -H 'Content-Type: application/json' -d '{
  "jsonrpc":"2.0","id":15,"method":"tools/call","params":{"name":"help","arguments":{"section":"rows"}}}'
```

### REST mirror

Same handlers, same bearer gate, same limits. Bodies are the tool arguments directly, except
`POST /api/screen`, which takes the screen document itself.

| Method & path | Body / query | Maps to |
|---|---|---|
| `GET /health` | — | public liveness |
| `GET /` | — | public landing page |
| `GET /.well-known/mcp.json` | — | public discovery |
| `GET /api/device` | — | `device_status` |
| `GET /api/screen` | — | `screen_get` |
| `POST /api/screen` | screen document (or `{"screen":…}`) | `screen_set` |
| `PATCH /api/screen/row/{id}` | `{value?,on?,tone?,label?}` | `row_update` |
| `GET /api/events?after=<seq>` | query | `events_get` |
| `POST /api/events/wait` | `{afterSeq, timeoutMs?}` | block until a new event or timeout (async) |
| `GET /api/alert` | — | list active alerts |
| `POST /api/alert` | alert arguments | `alert` |
| `DELETE /api/alert/{id}` | — | `dismiss` |
| `POST /api/ask` | ask arguments | `ask` (async) |
| `POST /api/ask/{id}/wait` | `{timeoutMs?}` | `wait_for_answer` (async) |
| `DELETE /api/ask/{id}` | — | `cancel_prompt` |
| `POST /api/presence` | presence arguments | `presence` |
| `GET /api/ha/states?entity=&domain=` | query | `ha_states` |
| `POST /api/ha/call` | `{domain,service,entity_id?,data?}` | `ha_call` |
| `GET /api/scenes` | — | `ha_scenes` |
| `GET /api/ha/config` | — | `ha_config_get` |
| `POST /api/ha/config` | `{url?,token?}` | `ha_config_set` |
| `POST /api/brightness` | `{percent}` | `set_brightness` (persisted) |
| `GET /debug/screen.ppm` | — | dev: stream a 320×240 PPM (gated) |
| `POST /debug/click` | `{"id":"<row>"}` | dev: replay a tap (gated); a pending prompt's option id answers it |

Unknown paths return `401` without a token and `404` when authenticated.

### Client configuration

**Claude Code** (remote HTTP, exact command):

```sh
claude mcp add --transport http cyd4agents http://<ip>/mcp --header "Authorization: Bearer <device-token>"
```

**OpenCode** (`opencode.json` or `~/.config/opencode/opencode.json`):

```json
{
  "$schema": "https://opencode.ai/config.json",
  "mcp": {
    "cyd4agents": {
      "type": "remote",
      "url": "http://<ip>/mcp",
      "headers": { "Authorization": "Bearer <device-token>" },
      "enabled": true
    }
  }
}
```

**Cursor** (`.cursor/mcp.json` in the project, or the global equivalent):

```json
{
  "mcpServers": {
    "cyd4agents": {
      "url": "http://<ip>/mcp",
      "headers": { "Authorization": "Bearer <device-token>" }
    }
  }
}
```

**Stdio-only clients** — bridge on the agent side, not on the device:

```sh
npx -y mcp-remote http://<ip>/mcp --header "Authorization: Bearer <device-token>"
```

For `ask`, set the client's HTTP timeout to **≥ 30 s**: the response is a normal POST body held for
up to 25 s. Clients that need SSE cannot use the device directly (`GET /mcp` is `405` by design).

### Screen document

A screen is a title (optional), a `theme` (optional, default `slate`) and up to **8 rows**. It
carries values and bindings; it never carries pixels, colours, coordinates or images.

```json
{
  "title": "Home",
  "theme": "slate",
  "rows": [
    {"id":"living","type":"status","label":"Living","value":"21.5","unit":"°C","tone":"ok"},
    {"id":"klight","type":"toggle","label":"Kitchen light","on":true,"entity":"light.kitchen"},
    {"id":"setp","type":"stepper","label":"Setpoint","value":21.0,"min":16,"max":28,"step":0.5,
     "unit":"°C","entity":"climate.living","service":"climate.set_temperature","field":"temperature"},
    {"id":"scene","type":"action","label":"Good night","action":{"kind":"ha_scene","entity":"scene.good_night"}},
    {"id":"yes","type":"action","label":"Yes","action":{"kind":"event","event":"reply","data":"yes"}}
  ]
}
```

| `type` | Fields | Tap behaviour |
|---|---|---|
| `status` | `id`, `label`, `value`, `unit?`, `tone?`, `entity?`, `attr?` | Emits an event; with `entity` the poller keeps `value` current |
| `action` | `id`, `label`, `action{kind,…}` | Runs the action, then emits an event |
| `toggle` | `id`, `label`, `on`, `entity`, `service?` | Calls the service (default `homeassistant.toggle`) |
| `stepper` | `id`, `label`, `value`, `min`, `max`, `step`, `unit?`, `entity`, `service`, `field` | `−`/`+` clamp and call the service |
| `divider` | — | Visual separator; no id |

Action kinds:

| Kind | Shape | Effect |
|---|---|---|
| HA service | `{"kind":"ha","domain":"light","service":"toggle","entity":"light.kitchen"}` | `POST /api/services/light/toggle` |
| HA scene | `{"kind":"ha_scene","entity":"scene.good_night"}` | `POST /api/services/scene/turn_on` |
| Event only | `{"kind":"event","event":"reply","data":"yes"}` | Emits into the ring |
| Nothing | `{"kind":"none"}` | Visual affordance only |

`tone` is `ok`, `warn`, `err` or `muted`. `theme` is `slate`, `paper` or `contrast`. Limits: 8 rows,
title ≤ 32, label/value ≤ 24, unit ≤ 9,
entity ≤ 63, action data ≤ 40, request body ≤ 4096, screen document ≤ 3072. Unknown fields, bad ids
and over-limit values are rejected whole with `400`; nothing is partially applied.

## Repository structure

This is the tree as it exists, not a target.

```text
firmware/
  CMakeLists.txt, partitions.csv, sdkconfig.defaults   2.0 MB app + ~1.94 MB SPIFFS (D11)
  README.md                                             firmware-specific notes
  main/
    app_main.c, app.c, include/board.h                 init order, compiled welcome/ready screens, pins
    display/  touch/                                   ILI9341 + XPT2046, partial draws, calibration
    ui/       ui.c theme.h capture.c                     LVGL rows/modal/banner/strip, theme presets, PPM capture hook
    model/    model.c model_json.c                      cyd_screen_t, bounded in-place JSON
    events/   events.c                                  ring[16], one pending prompt, alerts, presence
    net/      wifi.c httpd.c httpd_helpers.h mcp.c ha.c provision.c
                                                        server, async handlers, JSON-RPC, HA, serial NVS
    store/    screen_store.c                            two-slot SPIFFS cache + NVS pointer
    status/   status.c                                  RGB status LED + persisted backlight
    json.c, args.c                                      bounded JSON cursor + argument lookups
sim/                                                    host LVGL renderer, fixtures and references
tests/                                                  clang host tests + ESP-IDF stubs
scripts/                                                fw-build.sh, fw-flash.sh, fw-test.sh,
                                                        sim-render.sh, sim-check.sh, check-secrets.sh, check-docs.py
docs/                                                   architecture, API, invariants, process, plan, decisions, debugging
package.json                                            npm script aliases only — no runtime dependency
```

## Scripts

| Script | What it does |
|---|---|
| `fw:build` | Build firmware in `espressif/idf:release-v6.2` (Docker volume) |
| `fw:flash` | Flash bootloader + table + app with host `esptool` |
| `fw:test` | Host `clang` tests of the pure modules and the sim fixtures |
| `sim` | Render the simulator fixtures to PNGs |
| `sim:check` | Render and pixel-diff against `sim/reference/` (the CI visual gate) |
| `check:secrets` | Fail if a credential shape is committed |
| `check:docs` | Check local Markdown links and heading anchors |
| `provision` | **not implemented** — send `CYDWIFI` / `CYDHA` / `CYDTOKEN` over serial |

## Testing

Three layers exist:

1. **Host module tests** (`npm run fw:test`) — bounded JSON parse/write and malformed input, screen
   model validation and limits (including the `theme` field), event-ring overflow/drop counting, MCP
   argument lookups, the two-slot store, HA parsing/validation and the scene-line parser, the HTTP
   helpers, and the pure LED/heap-guard/WiFi-backoff helpers. These run without ESP-IDF or a board.
2. **Simulator** (`npm run sim:check`) — the firmware's own model/UI rendered on the host with LVGL
   9.6 and pixel-diffed against committed references (8 fixtures, including slate/paper/contrast).
   This is the automated visual gate in CI.
3. **On-device checks** — `/health`, `device_status`, the serial heartbeat (`heap=`, `free_block=`,
   `rev=`), real taps, and the two bearer-gated development endpoints (`GET /debug/screen.ppm`,
   `POST /debug/click`). The panel is the visual authority; the human confirms it. There is no
   on-device PNG (D10).

CI runs host tests, the simulator diff, the secret scan and the docs check on every push, plus an
optional, clearly-separate ESP-IDF container build job that needs Docker/network.

## Roadmap

Honest state: M0–M10 are delivered (M10 as the interface-polish pass); M5's hardware checks have been
exercised with HA configured on the reference unit. See
[`docs/PLAN.md`](docs/PLAN.md) for per-milestone status and known gaps.

- **M0–M2** — toolchain, host tests, CI, simulator, `/health` + WiFi provisioning, screen model,
  LVGL renderer, two-slot persistence: **delivered**.
- **M3–M4** — MCP layer with 18 self-describing tools, event ring, alerts, async `ask`: **delivered**.
- **M5** — Home Assistant: client, per-entity poller, write-only runtime config, any-entity reads and
  the all-scenes listing delivered and **exercised with HA configured** on the reference unit (a real
  sensor read and a reversible `light.desk_light` toggle).
- **M6–M8** — brightness persistence, RGB status, reconnect/backoff, offline render, dev endpoints,
  simulator in CI, discovery, `help`, integration hardening: **delivered**.
- **M9** — README Agent API reference (all functions + examples): **done**.
- **M10** — interface polish: slate/paper/contrast theme presets, symbol icons, status strip, modal
  and banner motion, 8-row scroll: **delivered**, with the em-dash placeholder documented as an
  ASCII `-`.

Deferred deliberately: icons (text-only rows in v1), audio, OTA, mDNS, free-text input, multi-agent
screens, persistent event history, always-on subscriber, a dev CLI. See
[`docs/DECISIONS.md`](docs/DECISIONS.md).

## Contributing

Read [`AGENTS.md`](AGENTS.md) first — it is the contract, and it applies to humans too. The numbered
rules in [`docs/INVARIANTS.md`](docs/INVARIANTS.md) must never break. [`CONTRIBUTING.md`](CONTRIBUTING.md)
has the workflow.

## License

MIT — see [LICENSE](LICENSE).
