# Architecture

One part: **the device is the server.** It owns the state, serves the protocol, renders the screen
and talks to Home Assistant. There is no daemon, no host process and no shadow copy at runtime; the
Node toolchain is build, flash and provision only.

```
 agent (Claude Code / OpenCode / Cursor / any MCP client)
        │  HTTP  POST http://<cyd-ip>/mcp       JSON-RPC 2.0, Bearer token
        │  HTTP  GET/POST http://<cyd-ip>/api/*  humans, curl, scripts
        ▼
 ┌──────────────────────── CYD firmware (ESP-IDF 6.2 + LVGL 9.6) ───────────────────────┐
 │  esp_http_server :80                                                                  │
 │   ├─ /mcp          mcp.c      JSON-RPC: initialize, tools/list (19, static), tools/call   │
 │   ├─ /api/*        routes     screen, events, alert, ask, presence, ha, device, config    │
 │   ├─ /debug/*      bearer     dev build only: screen.ppm, click (compiled out by default) │
 │   ├─ /health / /.well-known/mcp.json  public  liveness, landing page, discovery           │
 │   └─ (no /ws)      deleted    host protocol removed → frees DRAM                      │
 │  handlers → model / events / ha / store                                                   │
 │   ├─ model.c       cyd_screen_t (8 rows, fixed arrays) + JSON read/write;             │
 │   │                cyd_model_patch_row() patches one row in place                     │
 │   ├─ events.c      ring[16], prompt (1 pending), alerts; semaphores for waiters       │
 │   ├─ ha.c          esp_http_client → HA REST; validation, attrs, runtime config; poller    │
 │   ├─ store         screen model → SPIFFS two slots + NVS pointer (restore at boot)         │
 │   ├─ ui/           LVGL renderer: rows, modal, banner, status strip (title bar opt-in)     │
 │   └─ status/       RGB LED, persisted backlight; heartbeat lives in app_main.c             │
 └───────────────────────────────────────────────────────────────────────────────────────┘
        │  HTTP  GET /api/states/<entity>,  POST /api/services/<domain>/<service>
        ▼
 Home Assistant (LAN, long-lived token in NVS)
```

## Why the device is the server

The prior project (`cyd-macropad`) put state and logic in a TypeScript daemon and made the device a
dumb renderer. That split was right for a *macropad*: it executes shell commands and synthesises
keystrokes, which a €15 board cannot do, and it needs a host anyway.

This product has the opposite requirement. The whole value is that an agent can reach a display in a
room with **no laptop awake, no service running, no account**. A host daemon would reintroduce
exactly the thing we are removing: another process that must stay up, be updated, and be found on
the network.

So the inversion is the product. It is affordable because the host-facing protocol is gone:

- **The screen model is small.** Eight fixed rows, a title, a revision: ~2 KB of static DRAM, not an
  arbitrary document tree.
- **MCP is a thin dispatcher.** `tools/list` is a `const char[]` in flash; `tools/call` parses the
  envelope and a per-tool handler writes a bounded response. There is no schema engine, no session
  state and no SSE stream to keep open. The listing is self-describing (21 tools with descriptions
  and input schemas), so the flash string is ~16 KB and the response buffer is 16 KB.
- **Deleting WebSocket frees more than the server needs.** The prior firmware spent ~27 KB of static
  DRAM on a WS frame reader, four WS send buffers and the serial host link. The on-device server adds
  ~14 KB static, and LVGL draws from the same heap instead of reserving its 64 KB built-in pool
  ([D16](decisions/D16-lvgl-clib-malloc.md)); the accepted unit idles around 85 KB free (see the
  budget below).

What we lose: arbitrary plug-ins, shell actions, and the ability to change behaviour without a
reflash. Those are deliberate (D01). What we keep: the device renders offline, and a reboot restores
the last screen before the network even starts.

## Module map — firmware (`firmware/`)

| Path | Responsibility |
|---|---|
| `main/app_main.c` | Init order as built: NVS → display → touch → capture → status LED → **display-policy preload** → token → model → events init → HA config → SPIFFS store mount → **event journal attach/replay** → **events housekeeping task start** → LVGL UI → serial provisioning task → restore cached screen (or compiled welcome) → TCP/IP stack (`cyd_net_init()`, I15) → WiFi station (skipped without credentials) → HTTP server → HA poller task (only when the station started) → heartbeat task (which starts SNTP once WiFi has an IP and applies the display policy each tick). The panel restores before the network, and lwIP exists even when there is no station, so an unprovisioned board serves nothing but stays up instead of resetting. |
| `main/app.c` | Compiled welcome and ready screens; row actions (action/toggle/stepper/status/timer) and the UI-owned sheet openers (climate, entity, message detail, timer), plus the thermostat Apply, scene-tap, entity-sheet and timer Start/Pause/Reset callbacks the renderer invokes; `ha_event` action taps queue `cyd_ha_event_async()`. UI-initiated HA calls are dispatched with `cyd_ha_call_async()` so no tap blocks the LVGL task; the optimistic model update and tap event happen first. Also the dev-only `POST /debug/click` deferred tap (including thermostat/status/entity/message pseudo ids) and the "agent replaced the screen" flag. |
| `main/include/board.h` | Pin definitions, panel geometry, buffer bounds. One place for every hardware constant. |
| `main/display/` | HSPI bus, ILI9341 init with the CYD/Adafruit power/VCOM/gamma table, backlight PWM, `mirror_flush()` (pixel-level horizontal flip), partial draw buffers ≤ 15 KB, **10 KB LVGL task stack**; `policy.c` the persisted display policy (NVS keys `tz_min`, `dq_*`, `th_*`: quiet hours + day/night theme schedule; pure rules in `include/display_policy_logic.h`) applied from the heartbeat under one mutex. |
| `main/touch/` | XPT2046 on the separate VSPI bus, compile-time raw ranges (per-board; never copy another board's), debounce, panel-relative coordinates, no X mirror. |
| `main/ui/` | `ui.c` screen lifecycle and all row renderers (status, action, toggle, stepper, divider, and the dashboard rows climate, multi_status, scene_bar, message, entity, timer, clock), the `ask` modal, the thermostat sheet, the entity action sheet, the timer Start/Pause/Reset sheet (a 1 Hz LVGL timer repaints countdowns from RAM state), the message detail sheet (sender/UTC-timestamp header, scrollable full text, close icon), the device-status sheet, a transient toast, the alert banner, the status strip (connection dot, local date-time footer, title, WiFi/HA/alert/presence cluster), an opt-in title bar (off by default), and status-line updates. A change signature gates every sync so the 2 s heartbeat does not redraw a static screen. `theme.h` the three preset token sets (slate default, paper, contrast) with per-preset colours, spacing, fonts and touch targets; `ui_logic.h` the pure clamp/modal-geometry/scene-slot/message/timestamp/uptime/countdown/clock/footer-datetime helpers the host tests exercise; `capture.c` the flush hook that streams a PPM for the development-only `/debug/screen.ppm`. Owns every rectangle. |
| `main/model/` | `model.c` the fixed-array `cyd_screen_t` and in-place row patching (status, action, toggle, stepper, divider, plus the dashboard rows climate, multi_status, scene_bar, message, entity, timer and clock), the timer state machine (`cyd_model_timer_control`/`timer_tick`, RAM-only), the poller setters, semantic screen equality for the `screen_set` no-op, device-owned message `ts` stamping/preservation, and the `theme` enum; `model_json.c` bounded in-place JSON parse and the writer for `screen_get`; `entity.c` the pure entity-row rules (domain whitelist/inference, the fixed action → HA-service table behind the sheet, live-state tone, number stepping and service bodies), host-tested by `tests/test_entity.c`. |
| `main/events/` | `events.c` holds the event history — a durable SPIFFS journal (`event_log.c`, newest 64 records, wall-clock `at`, compacted when full) with a 16-entry RAM ring as the hot copy, staging buffer and fallback — plus monotonic `seq`/`dropped`, the one-pending-prompt state machine and its semaphores, alerts (including scheduled `alert {at}` slots), presence, and the 500 ms housekeeping task. `cyd_events_add` writes only the ring; `cyd_events_flush` appends/compacts on that task (D24, I17); `events_get` streams the journal on demand (no RAM history cache), merges un-flushed ring events and paginates with `more`. |
| `main/net/` | `wifi.c` the idempotent `cyd_net_init()` (lwIP + default event loop, I15), NVS credentials, the DHCP hostname, a coarse lifecycle state and backoff reconnect; `httpd.c` `esp_http_server` (refuses to start without lwIP), the bearer gate, REST routes, public landing/discovery and the async handlers; `mcp.c` JSON-RPC dispatch and the 21 self-describing tools; `ha.c` `esp_http_client`, validation, attribute subset, runtime config, the per-entity poller, the fixed `ha_scenes`/`ha_entities` templates, `cyd_ha_event_async` (tap-fired HA events) and the bounded FIFO / 8 KB worker that also drains the non-blocking tap path; `provision.c` serial NVS lines (`CYDPROV` JSON, legacy `CYDWIFI`/`CYDHA`/`CYDTOKEN`, `CYDRESTART`) and the device token, with `provision_json.c` holding the pure, host-tested parser and the 1024-byte line buffer. |
| `main/time/` | `clock.c` starts SNTP (`pool.ntp.org`) once WiFi has an IP (idempotent call from `refresh_status()` in the heartbeat loop) and exposes `cyd_clock_epoch()` (UTC seconds, 0 while unsynchronised); the model uses it to stamp message rows. Host tests link the stub in `tests/stubs/`. |
| `main/store/` | `screen_store.c` **two-slot** SPIFFS cache plus an NVS pointer: write the inactive slot, read it back, commit the pointer. Restored at boot; a torn write leaves the previous slot intact (I6). 0.2.7 classifies saves (M2): a structural change writes through, a value-only change coalesces into one 4096 B copy flushed by a 1 s `esp_timer` off the LVGL task (I17), and a load flushes first. |
| `main/status/` | `status.c` state-driven RGB status LED (active-low, refreshed by a timer from WiFi/HA/prompt/agent state, no polling task), the persisted backlight percent (NVS, restored after display init), and the heap guard (`cyd_heap_guard_admit`/`error`, the freeze thresholds). |
| `json.c`, `args.c` | The bounded JSON cursor and top-level argument lookups shared by the model, MCP and REST paths. |
| `partitions.csv` | `factory` app **2.0 MB** + `storage` SPIFFS **~1.94 MB** (0x1F0000), no OTA (D11). |

There is no `proto/` directory: the host wire protocol was deleted, not ported. There is no
`screenshot.c`: the device does not produce images (D10).

## Data flow: "an agent sets a screen"

1. The agent sends `tools/call` `screen_set` (or `POST /api/screen`) with `{title, theme?, rows[]}`.
   `theme` selects one of the three presets (slate default, paper, contrast).
2. The bearer gate accepts it; `mcp.c`/`httpd.c` hands the body to `model_json.c`.
3. The parser walks the body **in place** with a bounded cursor: ≤ 4 KB body, ≤ 3 KB screen, ≤ 8 rows,
   field lengths enforced, unknown fields rejected with a `400` naming the field (I3).
4. `model.c` fills `cyd_screen_t`, stamps changed message rows with the device wall clock (keeping
   unchanged timestamps), assigns `rev = previous + 1`, and `store/screen_store.c` writes the
   inactive SPIFFS slot, reads it back and commits the NVS slot pointer (I6). A structural change
   writes through; a value-only `row_update` coalesces into a bounded RAM copy that a 1 s timer
   flushes (M2, I17).
5. `ui/` rebuilds the row widgets. `screen_set` may rebuild the screen; `row_update` patches one row's
   value/tone/label in place, so a polled sensor does not flicker (I2).
6. The handler returns `{rev}`. A reboot after this point restores and renders the same screen.

Steps 1–6 are the whole feature, and none of them involves a second machine.

## Data flow: "a touch answers an ask"

1. An agent calls `ask` with a question and options. `events.c` records the single pending prompt and
   `ui/ui.c` draws the modal over the current screen.
2. Both surfaces clone the request with `httpd_req_async_handler_begin()` and hand it to a
   short-lived task, so the HTTP worker is free immediately (I10): the **REST mirror** for
   `/api/ask` and `/api/ask/{id}/wait`, and the **MCP dispatcher** for a `tools/call` whose tool is
   `ask` or `wait_for_answer`. The task parks on a semaphore for up to 25 s and writes the response;
   the answer still returns in the same call. `/api/events/wait` uses the same pattern, and every
   other MCP method/tool stays synchronous.
3. XPT2046 interrupt → `touch/` debounces and maps the point to an option rectangle in the modal.
4. On a tap, `events.c` resolves the waiter with the option id, appends an `answer` event to the
   event history (ring now, journal on the next 500 ms flush), and `ui/ui.c` removes the modal.
5. The handler writes `{promptId, option}` and returns it **in the same tool call**. If the
   25 s call window expires first, it returns `{promptId, timeout:true}`; the prompt is held for a 10 s
   grace for `wait_for_answer` (or `cancel_prompt`), then dismissed with a `prompt_expired` event.

A new `ask` replaces a pending one (the old call resolves with a `replaced` outcome and an event).
The prompt also has a 5-minute lifetime after which it auto-cancels and the panel returns to the screen.

## Data flow: "a bound row follows Home Assistant"

1. `ha.c` starts after WiFi is up and staggers its first poll; it never blocks the LVGL task.
2. Every 5 s it calls `GET /api/states/<entity>` for each bound row — never the full `/api/states`
   dump, which is too large for the 2 KB response buffer (I11). At most 8 bound entities, counting
   status/toggle rows, climate rows and each entity-bound `multi_status` item.
3. The state string is copied into the row via `cyd_model_set_row_value()` (status rows) or
   `cyd_model_set_row_on()` (toggle rows); a climate row is filled by `cyd_model_set_row_climate()`
   (current/target temperature, unit and the min/max/step range), an `entity` row by
   `cyd_model_set_row_entity()` (live state, numeric value, tone and on flag), and a `multi_status`
   item by `cyd_model_set_row_item_value()` (its named attribute, else the entity state). Each setter bumps
   `rev` only when a value actually changed, so LVGL redraws only that row. `ha_states` can also
   return a fixed attribute subset (`friendly_name`, `unit_of_measurement`, `current_temperature`,
   `brightness`, `temperature`, `min_temp`, `max_temp`, `target_temp_step`) and can read any named
   entity directly; the poller itself uses the state string, the climate attributes and, for a
   `multi_status` item, one named attribute.
4. A tap on a `toggle`/`stepper`/HA `action`/`ha_event`/scene button/thermostat Apply/entity-sheet
   button validates the components, writes its event and optimistic model update, then **queues**
   `POST /api/services/<domain>/<service>` (with `{"entity_id": …}` and optional data) — or
   `POST /api/events/<event>` (`{"data":"<text>"}`, `{}` when empty) for `ha_event` — on the bounded
   FIFO drained by the 8 KB `ha_http` worker and returns to the renderer immediately. A transport failure raises a deferred toast; the
   poller reconciles. The LVGL task never holds its lock across the request (I16). Only the MCP/REST
   surfaces call the blocking `cyd_ha_call()`.
5. A failed poll marks HA `down`; bound rows render `-` with a red dot and retries back off. Recovery
   is automatic and visible in `device_status.ha`.
6. The endpoint can be reconfigured at runtime (`ha_config_get`/`ha_config_set` or
   `GET`/`POST /api/ha/config`); the token is write-only and the poller starts if it was idle.
7. `ha_scenes` and `ha_entities` are separate from the poller: on demand each sends **one fixed**
   `POST /api/template` (no caller input; the entities one embeds a whitelisted domain literal in a
   compile-time table) and parses `entity_id|name` (scenes) or `entity_id|state|name` (entities) lines
   out of a 4 KB capture, returning at most 48 entries or a structured `503` (I11 as amended by
   [D15](decisions/D15-ha-scenes-fixed-template.md)). Neither is ever scheduled and neither fetches
   the dump.
8. An `entity` row's sheet is the generic control surface: `entity.c` maps the row's domain to a
   fixed list of actions (label + HA service), and the renderer draws those buttons — or a -/+
   stepper for `number`/`input_number`. The action layer applies the optimistic row update and queues
   `cyd_ha_call_async()` exactly like a toggle; nothing in the sheet can name a service or an entity
   the row did not already carry.

## Resource budget (the real constraint)

Baseline measured on the prior firmware (WiFi + WebSocket + LVGL + store): **~35 KB free heap,
~24 KB largest free block, 1.33 MB of a 1.5 MB app partition used.** The server has to fit where the
host protocol was, because there is no PSRAM to borrow from.

**Removed — the host-facing protocol:**

| Item | Bytes (static DRAM) |
|---|---|
| WS frame reader (`FRAME_OVERHEAD + 8192`) | ~8.2 KB |
| 4 × WS send buffers (`4 × (7 + 4200)`) | ~16.8 KB |
| Serial protocol link + press queue (host path) | ~2 KB |
| **Freed** | **~27 KB** |

**Added — the on-device server:**

| Item | Bytes |
|---|---|
| HTTP request body buffer (≤ 4 KB, transient per request) | 4 KB heap, freed |
| JSON-RPC / REST response buffer (16 KB, transient per request) | 16 KB heap, freed ([D13](decisions/D13-bounded-transient-allocations.md)) |
| HA response buffer (2 KB, reused per request) | 2 KB static |
| HA scene/entity template capture (one fixed template, per call, freed) | 4 KB heap ([D15](decisions/D15-ha-scenes-fixed-template.md), H3) |
| Tap-path HA job queue (depth 4, drained by the HA worker, allocated once) | ~2.8 KB heap ([D17](decisions/D17-tap-ha-dispatch-off-lvgl-task.md)) |
| Screen model (`cyd_screen_t`, 8 rows) | ~2 KB static |
| Model write scratch (`cyd_screen_t`, per `screen_set`/`screen_edit`, under the model lock, freed) | 5,808 B heap (H3) |
| Boot restore cache, PPM capture chunk, serial provisioning buffers (per use, freed) | 12,642 B heap, no longer static (H3) |
| `screen_edit` scratch (one row + the ids seen in a `set`, static so the HTTP worker stack stays small) | ~1 KB static |
| Event ring (16) + prompt + alerts | ~2 KB static |
| Parsed JSON scratch (in-place, no extra allocation) | 0 |
| LVGL built-in pool (`LV_MEM_SIZE`; removed by [D16](decisions/D16-lvgl-clib-malloc.md)) | ~64 KB static DRAM freed — LVGL now uses the ESP-IDF heap |
| LVGL row objects (~8 rows × ~3 objects × ~200 B) | ~5 KB heap |
| **Added** | **~7 KB static + up to ~8 KB transient heap** |

At rest the server is roughly break-even with the freed protocol; a request holds one 4 KB body and,
for a tool call, one 4 KB tool-result buffer, both freed before the handler returns (the reply is
streamed, so no whole-response buffer exists). The boot log prints
`heap=… free_block=…`; a heap guard fails a request gracefully rather than crashing. With D16 the
~64 KB LVGL pool is no longer reserved: on the accepted unit, idle heap rose from 40,132/29,696
(0.2.2) to about 85 KB free / 59 KB largest block, and **0.2.7 (H3)** moved 22,546 B of rarely used
buffers from permanent `.bss` to per-use checked heap, so idle heap is about **105–108 KB free /
94 KB largest block**; an 8-row screen still leaves ample room.
If the server does not fit on hardware, the fallbacks are, in order: reduce the response buffer deliberately (and shorten
the tool listing), reduce rows from 8 to 6, slow the HA poll, or move to the ESP32-S3 (PSRAM)
variant. The budget is a design input, not a post-hoc excuse.

**Flash:** re-partition to `factory` **2.0 MB** + `storage` SPIFFS **~1.94 MB** (D11). Removed
protocol code offsets the added JSON/MCP/HTTP-client code; the image size is measured on every build.

## Discovery on the LAN

The device is the server, so a client must be able to name it before it can call `/mcp`. There is **no
mDNS responder** in v1 (D08): `espressif/mdns` was measured at **~50 KB of static DRAM**, which would
consume most of the ~85 KB idle / ~55–59 KB largest-block recovery that [D16](decisions/D16-lvgl-clib-malloc.md)
bought for the HTTP server. The chosen path is a **DHCP hostname plus a reservation**:

- `wifi.c` calls `esp_netif_set_hostname()` on the default STA netif with **`cyd4agents`** before the
  station starts, so the DHCP request carries option 12 and the router's lease shows the name.
  A router failure to set it is logged and ignored — connectivity never depends on the name.
- Add a DHCP reservation for MAC **`78:1c:3c:2c:62:e4`** (reference unit; printed on the installer
  card) so the lease is stable. Where the router registers leases in local DNS, `cyd4agents.lan`
  resolves; elsewhere the reserved IP is the address.
- The gated `device_status` and the public `/.well-known/mcp.json` both expose `hostname`, so a
  client that already reached the IP can learn the intended name.
- SSDP/UPnP and custom UDP beacons are deliberately skipped: another listener and multicast surface
  for no consumer on this device.

The IP printed by `joined "<ssid>" ip=…` and the heartbeat is always the fallback.

## Hardware

Target board: **Sunton ESP32-2432S028R**, the original micro-USB revision (the CYD2USB revision adds
USB-C and different panel batches). Sources: [board overview](https://www.espboards.dev/esp32/cyd-esp32-2432s028/)
and [datasheet](https://cdn.espboards.net/boards/cyd-esp32-2432s028/docs/datasheet.pdf).

- **SoC:** ESP32 dual-core at 240 MHz, **520 KB SRAM**, **4 MB flash**, **no PSRAM**.
- **Display:** 2.8" 240×320 TFT with an **ILI9341** controller; some later batches ship **ST7789**,
  so the panel is identified by behaviour, not silkscreen (wrong variant = white screen).
- **Touch:** XPT2046, resistive, single-point.
- **Serial:** CH340 UART bridge (no native USB).
- **RGB LED:** **active-low**, R GPIO4 / G GPIO16 / B GPIO17.
- **Extras:** backlight GPIO21; speaker GPIO26 through an 8002A amplifier on DAC2; LDR GPIO34;
  BOOT GPIO0.

| Function | Pins | Bus / note |
|---|---|---|
| Display ILI9341, landscape 320×240 | SCK 14, MOSI 13, MISO 12, CS 15, DC 2, BL 21 | HSPI (SPI2) |
| Touch XPT2046 | CLK 25, MOSI 32, MISO 39, CS 33, IRQ 36 | VSPI (SPI3) |
| microSD (unused in v1) | CS 5, CLK 18, MISO 19, MOSI 23 | VSPI, separate CS |
| RGB LED (active low) | R 4, G 16, B 17 | `ledc` |
| Backlight | 21 | `ledc` PWM |
| Speaker | 26 | 8002A amp, DAC2 |
| LDR | 34 | ADC |
| BOOT button | 0 | strapping pin |
| Free | 22, 27; 35 input-only | — |

Two buses exist because the board wires them that way. Treating display and touch as one bus hangs
the display during init; see [`DEBUGGING.md`](DEBUGGING.md#display-initialises-then-hangs). With only
GPIO22/27 free (plus input-only 35), v1 adds no buttons, no key matrix and no audio — the speaker is
deferred even though the amplifier is wired.

## Display hardware (bring-up findings)

The panel is **ILI9341**, not ST7789: the ESPHome build for this board also compiles the ST7789
driver, which is not evidence of the controller. Driving it as ST7789 produced portrait, corrupted
output. Full write-up: [`DISPLAY-HARDWARE.md`](DISPLAY-HARDWARE.md). The two findings that cost real
time:

- **IDF's default ILI9341 VCOM/gamma table washes this panel grey.** `display.c` passes the classic
  CYD/Adafruit vendor init sequence through `ili9341_vendor_config_t.init_cmds`; the dark theme's
  blacks are correct with it and lifted without it. Fix the panel init, never the theme.
- **A 2 KB local in an LVGL tap handler overflowed a 6 KB task stack and rebooted the board.** The
  LVGL task stack is **10 KB** (`port_config.task_stack`). The symptom is a tap event in the ring
  with no following `model: screen set` line and then a fresh boot.

Also unchanged: MADCTL is inert on this unit, so orientation is corrected by flipping **pixels** in
`mirror_flush()`; colour order is **RGB**; there is no hardware reset pin.

### Development endpoints

Two bearer-gated routes exist for bring-up only, not as product API, and are compiled out of release
images by `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS` (default `n`):

- `GET /debug/screen.ppm` — streams the LVGL framebuffer as a 320×240 PPM (`P6`) via the flush hook;
  no full framebuffer is allocated.
- `POST /debug/click {"id":"<row>"}` — replays a row action from the LVGL task without a physical tap; a pending prompt's option id answers it
  (used to reproduce the stack overflow above). Because it can answer an `ask`, it must not ship.

## Storage and state

| Location | Holds | Authority |
|---|---|---|
| NVS | WiFi credentials, HA base URL, HA long-lived token, device API token, brightness, display policy (`tz_min`, `dq_on/from/to/bri`, `th_sched/day/night`) (`cyd` namespace) | device-local, **authoritative** |
| SPIFFS `storage` | the screen JSON in **two slots** (`/spiffs/screen.0`, `/spiffs/screen.1`) with the active slot named by an NVS pointer; the event journal `/spiffs/events.log` (16-byte header + up to 64 × 102-byte records, D19) | screen is a **cache**, always replaceable; the journal is durable event history |
| RAM | `cyd_screen_t`, event ring[16] (journal hot copy/fallback), pending prompt, alerts, presence, HA state | live state; without a journal the ring is lost on reboot |
| Flash (image) | firmware, default boot screen, static `tools/list` JSON | read-only |

There is no database and no file outside the device. A screen document never contains a credential;
secrets are not serialised into SPIFFS (I9).

## What was deleted from the prior host protocol, and why

| Deleted | Why |
|---|---|
| `WS` frame reader + 4 × send buffers | The device no longer receives a pushed layout from a host; agents write the model directly. ~25 KB of DRAM returned. |
| Serial host link + press queue | There is no host to queue presses for. A tap resolves locally or emits into the device ring. ~2 KB returned. |
| `HELLO` / `HELLO_ACK` / `LAYOUT` / `PRESS` / `SET_PAGE` | The host protocol's whole vocabulary. `screen_set`/`row_update` and the event history replace it with fewer states. |
| Host daemon, profiles, action executor | State and action semantics moved to the device (D01); the host no longer exists at runtime. |
| `screenshot.c` / framebuffer dump | No on-device PNG (D10); verification is the screen model + panel, the simulator's pixel diff and the `/debug/screen.ppm` dev hook (development build only). |
| mDNS responder | Not in v1: measured at ~50 KB static DRAM, which would consume the post-D16 ~85 KB idle / ~55–59 KB block recovery. Discovery is a DHCP hostname (`cyd4agents`) plus a reservation (D08). |
| Layout grid / theme tokens / icon pipeline | Replaced by the row model (D02). Icons are deferred; v1 rows are text and controls only. |

Keeping any of these would have cost DRAM the server needs, or preserved a host-shaped concept that
no longer has a host.

## Related

- [`INVARIANTS.md`](INVARIANTS.md) — the properties above, stated as testable rules.
- [`MCP-API.md`](MCP-API.md) — routes, tools, screen JSON, limits and errors.
- [`PLAN.md`](PLAN.md) — milestone order and acceptance checks.
- [`DECISIONS.md`](DECISIONS.md) — why each choice beat its alternative.
</content>
