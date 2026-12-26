# Plan

Milestone order for v1. Design lives in [`ARCHITECTURE.md`](ARCHITECTURE.md), rules in
[`INVARIANTS.md`](INVARIANTS.md), rationale in [`DECISIONS.md`](DECISIONS.md), the wire contract in
[`MCP-API.md`](MCP-API.md), commands in [`DEVELOPMENT.md`](DEVELOPMENT.md).

Every milestone ends on a check an agent can run itself. A milestone is not done because the code
compiles; it is done when its check passes on the real device where the check requires one.

**Repository state (v3 integration):** firmware + docs + host tests + simulator exist and the
firmware is accepted on hardware (board live on the LAN, `/health` returns `{ok,uptime}`; HA configured
at `http://<ha-host>:8123`). The v2 integration merged five worker branches
(the two-slot store, HA validation/attrs/config, the optional hidden title bar, the HTTP fixes, and
the simulator). The v3 integration merged three more: `ha_scenes` lists all HA scenes via one fixed
template (D15), the state-driven LED / WiFi recovery / heap guard, and the M10 theme presets and
polished UI. **0.2.3** moved LVGL to the ESP-IDF heap (D16: about 85 KB idle free
and 59 KB largest block, up from a 64 KB reserved pool) and shipped the security quick wins; the
development `/debug/*` capture routes are compiled out of release images. **0.2.4** adds the browser
onboarding card/QR and the DHCP hostname `cyd4agents` (D08 — still no mDNS). **0.2.5** fixed the
unprovisioned boot loop (F17): the TCP/IP stack is initialised unconditionally before the HTTP server
(I15), and the flasher page opens on a two-step flash → configure flow. An M11 data layer added the
`climate`, `multi_status`, `scene_bar` and `message` rows, an idempotent `screen_set` and the richer
HA poll, with its renderer in the UI. The earlier integration added the HA-config surface,
self-describing `tools/list`, the `help` tool, public discovery and the async `events/wait` handler.
**0.2.6** adds the generic `entity` row (12 whitelisted HA domains, a fixed action → service sheet)
and the `ha_entities` discovery tool, so **20 tools** are advertised (`screen_edit` was added as the
small-body screen path, and `\uXXXX` escapes now decode to UTF-8); it also fixes H2 by moving every
UI-initiated HA call off the LVGL task onto the HA worker (D17/I16). **0.2.7** is a memory and
persistence pass: H3 moved 18,450 B of rarely used file-scope buffers to per-use checked heap (boot
restore cache, PPM capture chunk, model write scratch, serial provisioning) and the 4 KB
scene/entity template capture to a per-call allocation (22,546 B of permanent DRAM freed), so boot
free heap rose by 18,368 B and the largest free block by 16 KB; M2 classifies saves and coalesces
value-only `row_update`s into one bounded buffer written by a 1 s timer off the LVGL task; M3/M7 trim
the redraw signature to what the screen shows and keep the status sheet fresh in place; M8 gives
`ha_states` a distinct 503 on a bound-snapshot OOM; L7 formats attributes without a fixed budget; and
L6 corrects the `status.attr` contract text. A model write-path `ESP_ERR_NO_MEM` now answers `503`
(`CYD_API_UNAVAILABLE`) and leaves the live screen untouched. **0.2.8** is a visual release: the
climate row title now leads with the same 8×8 accent dot the status row carries, via a reusable
`build_title_group()` helper, so the two title cards read consistently; no route, tool, limit or
memory behaviour changed. The current branch adds M13: message rows open a full-text detail sheet and
carry device-owned SNTP-stamped `ts` timestamps (D18). **M14 (the NTP follow-ups) is delivered and
flashed on the reference unit:** a durable, wall-clock-stamped event journal (D19, appends deferred
to the housekeeping tick by D24), a `timer` row and scheduled `alert {at}` (D20), an `ha_event`
action that fires a Home Assistant event on tap (D21), a persisted display policy for quiet hours
and a day/night theme schedule (D22), and a `clock` row, `device_status` `time`/`synced`/
`tzOffsetMin` and the footer date-time (D23). **12 row types, 21 tools, 27 simulator fixtures, 20
host test binaries.** **0.3.0** is the release that packages M13, M14 and the review fixes; the
browser flasher binaries/manifest/page were refreshed to it. The remaining deviation is the em-dash
placeholder; everything else is
delivered or recorded as an accepted/deferred deviation.

## M0 — repo, toolchain, scaffolding

Fresh ESP-IDF project with the reusable modules copied from `cyd-macropad` (display, touch, LVGL
port, SPIFFS/NVS plumbing); `partitions.csv` (2.0 MB app / ~1.94 MB SPIFFS); Node dev scripts
(`fw:build` in pinned `espressif/idf:release-v6.2`, `fw:flash` via host `esptool`, `fw:test`); CI:
build, host tests, docs link check, secret check, simulator diff.

**Done when:** `npm run fw:build` emits `cyd4agents.bin`; `npm run fw:test` is green; CI is green;
the secret scan finds nothing; `npm run sim:check` is green.

**Status: delivered.** `fw:build`, `fw:flash`, `fw:test`, `sim`, `sim:check`, `check:secrets`,
`check:docs` and the CI jobs exist. Latest measured image: **1,533,632 bytes** (`0x1766c0`), ~27 % of
the 2.0 MB app partition free (M14 review-fix release build; 0.2.8 was 1,506,944 bytes).

## M1 — on-device server bring-up

Port display/touch/UI. WiFi credentials from NVS with serial provisioning (`CYDWIFI`).
`esp_http_server` on :80 with a public `/health` (`{ok, uptime}`; the body was trimmed from the richer
`{fw, ip, heap, wifi, uptime}` for the security quick wins), the bearer gate around everything else,
and a five-second heartbeat logging `heap=`, `free_block=`. **No `/ws`.**
Public onboarding routes: a static landing page at `/` and discovery at `/.well-known/mcp.json`
(D14). The STA netif announces the DHCP hostname `cyd4agents` (option 12) so the lease and, where the
router registers it, `cyd4agents.lan` name the device; a reservation on MAC `78:1c:3c:2c:62:e4` keeps
the IP stable (D08 — no mDNS).

**Done when:** the device joins WiFi and `curl http://<ip>/health` returns `{"ok":true,"uptime":N}`;
re-provisioning works; a boot with no WiFi still renders the default screen; a request without the
token gets `401` on every non-public route.

**Status: delivered.** `/health` returns liveness (`ok` + `uptime`); `/` is a real landing page; discovery names
`/mcp` and the DHCP hostname; serial provisioning stores `CYDWIFI`/`CYDHA`/`CYDTOKEN`; no-WiFi boot renders the welcome
screen; every gated route returns `401` without the token, including unknown paths.

## M2 — screen model + renderer

`cyd_screen_t`, in-place bounded JSON parse for `screen_set`, JSON writer for `screen_get`, two-slot
SPIFFS persistence with an NVS pointer, the LVGL renderer for all five row types, the compiled-in
default boot screen, and REST `/api/screen` + `/api/screen/row/{id}`.

**Done when:** posting a 5-row screen makes the panel match; `row_update` changes one value with no
flicker; a reboot restores the screen; the simulator diff is within tolerance; malformed/oversized
documents return `400` and change nothing.

**Status: delivered.** All five row types render, `row_update` patches in place, `screen_set` bumps
`rev`, `/api/screen` + `/api/screen/row/{id}` work, the **two-slot store** writes the inactive slot,
reads it back and commits the NVS pointer (F4), and `sim:check` renders the fixtures against
committed references.

## M3 — MCP layer

`POST /mcp`: `initialize`, static `tools/list`, `tools/call` dispatch and the bearer gate, with
`GET /mcp` → `405`. Verify with a real client (`npx -y mcp-remote http://<ip>/mcp` or a scripted
JSON-RPC test).

**Done when:** an MCP client lists the full tool set and runs `screen_set` then `screen_get` over
WiFi; a missing token is `401`; an unknown method is `-32601`.

**Status: delivered.** An MCP client lists **20 tools** with self-describing descriptions and input
schemas (including the full screen document and `ask.options`), `screen_set`/`screen_get` work over
WiFi, an unknown method is `-32601`, and a missing token is `401`.

## M4 — events, prompts, alerts (the interaction heart)

Event ring and `events_get`; `alert`/`dismiss` with banner; `ask`/`wait_for_answer`/`cancel_prompt`
via `httpd_req_async_handler_begin()`; `presence`; `user_call`; LED and 30 s escalation.

**Done when:** an agent calls `ask`, the human taps, and the answer returns in the same call; a
timeout holds the prompt for a 10 s grace so `wait_for_answer` can continue; `alert` shows and dismisses; concurrent
requests do not deadlock; ring overflow is counted; a second `ask` replaces the first with an event.

**Status: delivered.** Ring/`events_get`, alerts/banner, `ask`/`wait_for_answer`/`cancel_prompt`,
presence, `user_call` and LED escalation work on hardware. **`ask`, `wait_for_answer` and
`POST /api/events/wait` run off the HTTP worker on both surfaces**: the REST routes and an MCP
`tools/call` for `ask`/`wait_for_answer` clone the request via the async handler (F3/F16, G13), so a
waiting call does not consume a worker. Ring overflow is host-tested and `dropped` is returned by
`events_get`.

## M5 — Home Assistant

`esp_http_client` with the token from NVS; `ha_states`/`ha_call`/`ha_scenes`; the bound-row poller
(per-entity `/api/states/<entity>`, 5 s, ≤8 entities); `toggle`/`stepper` execute services. The
endpoint is also configurable at runtime (`ha_config_get`/`ha_config_set`, `GET`/`POST
/api/ha/config`) without ever returning the token.

**Done when:** a bound sensor updates on the panel with no agent; tapping a toggle changes a real
light; a scene button works; HA down shows `-` and recovers; a TLS-only HA is documented as a
blocker, not worked around.

**Status: exercised on the accepted unit with a real HA (2026-12-06).**
`esp_http_client`, `ha_states`/`ha_call`/`ha_scenes`, the 5 s ≤8-entity poller, toggle/stepper service
calls and the write-only config surface are implemented. `domain`/`service`/`entity_id` are
charset-validated (F1); `ha_states` returns a fixed attribute subset and can read any entity directly
(F10). Once HA was configured on the accepted unit, the first real `/api/ha/states` call crashed the
device: the HTTP client ran on the 6144-byte HTTP worker with a ~3.8 KB `cyd_screen_t` reserved on
the same stack, overflowed, and corrupted the scheduler (F14, `LoadProhibited`). Fixed by moving all
HA I/O to a dedicated 8 KB `ha_http` task, capturing the response body via `HTTP_EVENT_ON_DATA`
(`esp_http_client_perform()` discards it), treating `null` HA attributes as absent, and returning a
structured `503` for every failure. Verified on hardware: `ha_states` returns the sensor value,
`ha_call` toggles `light.desk_light` off→on→off, `ha_scenes` lists every scene through one fixed
`/api/template` (D15), and the device does not reboot.

## M6 — hardware polish, persistence, docs

Backlight brightness persisted; RGB status (green idle / amber prompt / red error / blue agent call);
WiFi reconnect UI; offline behaviour; heap guard and watchdog policy; the simulator in CI; docs
brought up to date against the built behaviour; secret check green.

**Done when:** the full acceptance matrix passes on device and CI is green.

**Status: delivered except the HA-dependent rows.** Brightness is **persisted in NVS** and restored
at boot (F7); the **state-driven RGB LED** (green idle / amber prompt / red error / blue agent call)
refreshes on a timer from live state, WiFi reconnects with exponential backoff, the **heap guard**
refuses heavy work with a structured `503`, offline render and the two `/debug` endpoints exist; the
**simulator runs in CI** (`sim:check`, F8); docs are reconciled; the secret scan and docs check are
green.

## M7 — agent ergonomics

An `AGENTS.md` snippet for client repos; client config samples (Claude Code, OpenCode, Cursor,
`mcp-remote`); the optional dev CLI; a default-experience write-up; the security note.

**Done when:** an agent given only `http://<ip>/mcp` and the token can show a screen, ask a question,
and control an HA light without reading this repository.

**Status: delivered via README + discovery + `help`.** The README carries exact client configs and the
full Agent API reference (M9); `/.well-known/mcp.json` gives the endpoint before auth; the `help` tool
returns the screen/row/action/limits/client/auth guide from inside the device. No dev CLI exists
(deliberately out of scope).

## M8 — integration hardening (the five-branch merge)

Merge the finished worker branches onto `main`, union their tests, and finish the glue they did not
own: HA-config tools and routes, self-describing `tools/list`, the `help` tool, public discovery, the
async `events/wait`, and a documentation reconciliation.

**Done when:** every branch's tests run in one `fw:test`; `sim:check` passes; the build is green;
the ten-point audit is re-run and recorded.

**Status: delivered.** See [`AUDIT.md`](AUDIT.md) for the re-run and the remaining findings.

## M9 — README agent API reference (all functions + examples)

**Target:** a complete human-readable "Agent API" section in the README: every MCP tool with its
arguments and result, JSON-RPC examples for the common calls (`screen_set`, `ask`, `events_get`,
`ha_call`, `ha_config_set`, `help`), the REST mirror table, auth, discovery, and exact client configs
for Claude Code, OpenCode, Cursor and `mcp-remote`.

**Done when:** an agent or human can configure a client and call every tool from the README alone,
and the section matches `tools/list` (20 tools).

**Status: done.**

## M10 — Interface polish (LVGL 9.6)

**Delivered.** A design system (spacing, typography from the baked 14/20/28 px Montserrat fonts, tone
colours that drive a status dot and value text), symbol-font icons (no bitmaps) and motion for the
pressed/toggle/stepper states, modal and banner. **Slate is the default theme; Paper is a light
runtime preset; Contrast adopts a black, larger-type scale (28 px values, 44 px rows) — all three
(`slate` / `paper` / `contrast`) are runtime-selectable `theme` presets.** Scroll supports 6–8 rows
inside the row container while keeping 36 px targets. Constraints held: 320×240, no PSRAM, partial
draw buffers only, ~79 KB heap. The screen document carries `theme`, applied by `screen_set` and
persisted with the screen; see [`MCP-API.md`](MCP-API.md#screen-document).

**Known gaps:** the offline/unknown placeholder renders an ASCII `-` rather than an em dash `—`
because the baked fonts lack that glyph (adding it costs flash); the heap must stay within budget, so
shadows are kept small and only the modal/paper cards use one.

## M11 — Dashboard screen data layer and renderer

**Delivered — data layer and rendering, hardware-verified.** Four typed rows join the five existing
ones: `climate` (current/target/range/unit, filled by the poller), `multi_status` (up to 3 label/value
cells, entity/attr-bound cells polled), `scene_bar` (up to 4 scene buttons) and `message` (sender +
two-line text). The parser and writer enforce the new limits and round-trip them through
`screen_get`. `screen_set` is now a no-op (no `rev` bump) when the parsed document matches the
current screen. The poller fills climate rows and entity-bound `multi_status` items inside the same
≤ 8-entity budget, without churning `rev` on unchanged values; `cyd_ha_connected()` now reflects the
most recent HA HTTP call (states, call, scenes or poll). `device_status` adds `ssid`, `uptimeSec` and
`haUrl` (never the token). `scene.turn_on`, pressed feedback and a brief toast on failure), `message` (12 px sender + two-line
text with ellipsis) and the status sheet all render with the three themes. `cyd_ha_connected()` now
reflects the most recent HA HTTP call (states, call, scenes or poll). `device_status` adds `ssid`,
`uptimeSec` and `haUrl` (never the token). A change signature gates `cyd_ui_sync()` so the 2 s
heartbeat no longer redraws a static screen.

**Done when:** the UI renders the four new rows with the documented fields and the device acceptance
matrix is re-run. **Met:** host tests include pure UI-logic checks, the simulator covers every new row
type and both sheets (0 px against fresh references), the image builds and flashed, and the device was
verified (dashboard capture, thermostat set/restore against real HA, status sheet, 10 s idle with a
stable `rev` and byte-identical PPM, three-theme switch, no reboot).

## M12 — Generic entity rows and `ha_entities`

**Delivered — hardware-verified, see [`AUDIT.md`](AUDIT.md).** A tenth row type, `entity`, is a generic
Home Assistant control: `{id,label,entity,domain?,options?,min?,max?,step?}`. The domain is inferred
from the entity prefix and must be one of `light`, `switch`, `fan`, `cover`, `lock`, `media_player`,
`vacuum`, `scene`, `select`, `input_select`, `number`, `input_number` (`climate` keeps its own row).
The poller keeps the live state current inside the existing ≤ 8-entity budget and maps a tone. A tap
opens a sheet whose buttons come from one fixed table in `model/entity.c` (`homeassistant.turn_on`/
`turn_off`, `cover.*`, `lock.*`, `media_player.*`, `vacuum.*`, `scene.turn_on`, `select_option`,
`set_value` with a min/max/step stepper), so no screen value can invent an HA service. Every sheet
action writes the optimistic row value and queues `cyd_ha_call_async()` (I16). `ha_entities
{domain,limit?}` is the 20th tool: one fixed `POST /api/template` per whitelisted domain, 4 KB
capture, ≤ 48 entries, with the REST mirror at `GET /api/ha/entities?domain=&limit=`.

**Done when:** host tests cover the parser/validator/round-trip, domain inference, the action →
service mapping, the discovery parser/bounds and the poll update; the simulator covers an entity row
and each sheet shape; and the device acceptance rows 22–23 pass. **Met.**

## M13 — Message detail sheet and SNTP timestamps

**Delivered — see [D18](decisions/D18-message-detail-sheet-sntp.md).** A `message` row is now
tappable (accent arrow) and opens a read-only detail sheet: sender and `YYYY-MM-DD HH:MM UTC`
timestamp in the header, the full untruncated text in a vertically scrollable body, and a close icon
(backdrop tap also closes). `message` rows carry a device-owned `ts` (UTC epoch seconds): `time/clock.c`
starts SNTP (`pool.ntp.org`) once WiFi has an IP, the model stamps new/changed content and
re-stamps on `row_update {value}`, keeps `ts` for unchanged content (idempotent `screen_set`/
round-trip) and
offline boot restores, and omits it while the clock is unset. `screen_get` writes `ts`, the parser
accepts it for round-trips, and other row types reject it.

**Done when:** `npm run fw:test` covers the timestamp stamping/preservation rules and the UTC
formatter, `npm run sim:check` covers the new `message-modal` fixture (and the tap arrow), and the
device shows the sheet with the full text and timestamp on tap. **Met** — host tests (16 binaries,
1,611 checks) and `sim:check` (23 fixtures) green. On the accepted unit (dev build with `/debug/*`):
`screen_edit` stamped `ts` equal to host UTC; an identical re-post returned `changed:false` with the
same `ts`; `row_update` re-stamped; `/debug/click {"id":"note"}` opened the sheet and the PPM showed
sender `marvin`, `2026-12-26 08:04 UTC`, the full 117-char text and the close icon; `message-close`
returned to the dashboard. After flashing the release image (`/debug/*` **404**, boot heap
100,180 B / block 94,208 B) the cached message timestamp survived the reboot (`ts=1798272303`).

## M14 — NTP follow-ups: the device knows what time it is

The SNTP client from M13 unlocked features that were not possible on a board with no wall clock. Each
item lands as its own verified change with host tests, simulator fixtures where the UI changes, and
the documentation in the same change.

**Delivered — durable, wall-clock event journal (D19; flush deferred by D24).** Events carry a
device-stamped `at` (UTC epoch seconds, omitted while unsynchronised); the newest 64 events persist
in a SPIFFS journal (`/spiffs/events.log`, fixed 102-byte records, header with `dropped` +
`last_seq`) and replay at boot, continuing `seq` after the last stored event. `events_get` gains
`since` (wall-clock filter), streams the journal plus any newer ring events without a RAM cache, and
paginates with `more:true` / `nextSeq` when a reply cannot fit the 4 KB buffer. When full, the oldest
32 records are compacted away and counted in `dropped`. Review fix D24: `cyd_events_add` writes only
the RAM ring and the 500 ms housekeeping tick flushes/compacts the journal (`cyd_events_flush`), so
no SPIFFS write runs on the LVGL task (I17); `events_get` merges un-flushed ring events, and a power
cut loses at most the last ~500 ms (≤ 16 events). Host tests: `test_events` (246 checks) covers
`at`, `since`, deferred flush, reboot replay, pagination, compaction and a torn record.

**Delivered — timer row and scheduled alerts (D20).** A `timer` row (`label`, `seconds` 1–86400)
renders `M:SS`/`H:MM:SS`, repainting once a second from RAM state; a tap opens a Start / Pause /
Reset sheet that emits `timer` events (only for a control that actually changes state), and
completion raises a non-sticky "Timer done" alert and a `timer_done` event from the housekeeping
tick. Runtime state is RAM-only (reboot returns IDLE); a `screen_set` during a run stays a no-op;
`row_update` on a timer accepts `label` only. `alert` gains `at` (UTC epoch, ≤ 24 h ahead, needs a
synced clock): the slot is reserved invisibly and activates when the wall clock reaches it;
`dismiss` cancels it. Host tests: `test_timer` (94 checks) and the scheduled-alert checks in
`test_events`; simulator fixtures `timer` and `timer-modal`.

**Delivered — `ha_event` action (D21).** An action row kind `ha_event` (`event` `[a-z0-9_]+` ≤ 24,
optional string `data` ≤ 40; `domain`/`service`/`entity` and object `data` rejected) fires
`POST /api/events/<event>` on the configured HA endpoint through the HA worker queue
(`cyd_ha_event_async`), with `{"data":"<text>"}` (JSON-escaped, worst-case buffer) or `{}`; a
failure raises the existing toast. It gives the device a way to wake an HA automation (and through
it an agent) without one holding a call open, narrowing the always-on-subscriber gap. Host tests:
`test_action` (24 checks) and the HA double in `test_ha` (377 checks, URL/body/escaping/errors). No
UI change, no new fixture.

**Delivered — display policy (D22).** A persisted NVS policy (`display_config`,
`GET`/`POST /api/display`; 21 tools now) holds a fixed UTC offset (`tzOffsetMin`), a local quiet
window (`quietFrom`/`quietTo`, `quietBrightness`) and an optional day/night `themeSchedule`
(`dayTheme`/`nightTheme`). The 2 s heartbeat applies it: quiet hours dim the backlight to the
configured percent, a day/night schedule overrides only the rendered theme (the screen document's
`theme` is untouched), a pending prompt always shows at the user brightness, an explicit
`set_brightness` inside quiet hours wakes the panel for the rest of that window, and without a
synced clock nothing changes. Everything defaults off, so an unconfigured device behaves as before.
Strict types/ranges; the set path is heap-guarded (NVS write); policy/cache state is mutex-guarded
and the theme override takes the LVGL lock. Pure rules in `display_policy_logic.h` are host-tested
(`test_display_policy`, 65 checks); validation and echo via `test_api_device` (153 checks);
`tools/list` count 21 (`test_mcp`, 114 checks).

**Delivered — clock row, `device_status` time and footer date-time (D23).** A `clock` row (`label?`,
`showDate?` default `true`) shows local `HH:MM` from SNTP plus the display policy `tzOffsetMin`, with
a short date line (`Sat 26 Dec`) when enabled, repainted at 1 Hz without a model change (`--:--` while
unsynced); `row_update` on a clock accepts `label` only. `device_status` adds `time` (UTC epoch, 0
unsynced), `synced` and `tzOffsetMin`. The status-strip footer shows the local date-time
(`dd-mmm-yy hh:mm am/pm`, e.g. `26-Dec-26 01:51 pm`) between the connection dot and the screen name
(blank while unsynced; 1 Hz tick; content-sized right cluster). Host tests: `test_clock` (35),
`test_ui_logic` (93, incl. the footer formatter edge cases); simulator fixtures `clock` and
`footer-stress`.

**Review (2026-12-26).** Docs, code and security review of the M14 range (recorded in
[`AUDIT.md`](AUDIT.md#m14-review--docs-code-security-2026-12-26)) found and fixed: journal appends
on the LVGL task (D24, I17), `cyd_ui_set_status` racing the 1 Hz tick, the theme override not
repainting on its own, `row_update {on}` on timer/clock rows, a pause tap at a timer deadline
swallowing `timer_done`, `strtol` overflow in the `/api/events` query parser, a tight events-tick
stack, the compaction remove-while-open fallback, policy load/save validation gaps, and the docs
drift below (README/firmware README/AGENTS/INVARIANTS/DEVELOPMENT/DEBUGGING/threat model/SECURITY
brought up to 12 rows, 21 tools, 27 fixtures, 20 host test binaries).

**Host test suite:** 20 binaries, `0` failures (`npm run fw:test`); simulator 27 fixtures, `0` px
(`npm run sim:check`); `npm run check:docs` clean; `npm run check:secrets` clean; release image
1,533,632 B (`npm run fw:build`).

## Acceptance matrix (run at M6 / re-run on hardware)

| # | Check | Needs |
|---|---|---|
| 1 | `GET /health` returns `{ok,uptime}`; no token needed | device |
| 2 | Every other route returns `401` without a token; `/` and discovery are the only other public routes | device |
| 3 | `screen_set` of 5 rows matches the panel; reboot restores it (two-slot store) | device + human |
| 4 | `row_update` changes one value without flicker | device + human |
| 5 | MCP client lists **21** tools and calls `screen_get` | device |
| 6 | `ask` returns the tap in the same call | device + human |
| 7 | `ask` timeout holds the prompt 10 s; `wait_for_answer` answers within it | device + human |
| 8 | `alert` appears and dismisses; sticky needs `dismiss` | device + human |
| 9 | Bound sensor updates with no agent | device + HA |
| 10 | Toggle and scene change real HA state | device + HA |
| 11 | HA down renders `-` and recovers | device + HA |
| 12 | Boot with no WiFi renders the cached screen | device |
| 13 | Ring overflow is counted and ordered | host test + device |
| 14 | `sim:check` passes in CI | host |
| 15 | `/.well-known/mcp.json` returns 21 tools; `GET /` describes the device | device |
| 16 | `help` returns the usage guide; `ha_config_get` never returns a token | device |
| 17 | Brightness survives a reboot | device + human |
| 18 | `ha_scenes` lists real HA scenes; device does not reboot | device + HA |
| 19 | `screen_set` with slate/paper/contrast renders; in a dev build `/debug/screen.ppm` differs per preset; no reboot | device |
| 20 | The four dashboard rows render; a climate row's thermostat sheet changes real HA state with no reboot and is restored | device + HA |
| 21 | 10 s idle on a static screen: `rev` stable and two captures byte-identical (no 2 s flicker) | device |
| 22 | `ha_entities` lists real entities for every whitelisted domain; an unsupported domain is `400` without a request | device + HA |
| 23 | An `entity` row shows live state and each sheet control changes real HA state with a responsive UI, no reboot and a restored dashboard | device + HA |
| 24 | A `message` row opens a sheet with the full text, sender and device-stamped UTC timestamp; close/backdrop dismisses; `ts` survives reboot | device + human |
| 25 | `events_get` after a reboot returns the event recorded before it with its `at`, continuing `seq`; `since` filters by wall clock | device |
| 26 | A `timer` row counts down, the sheet's Start/Pause/Reset work, completion raises "Timer done" + `timer_done` | device + human |
| 27 | `alert {at}` appears at the wall-clock time (≤ 24 h, synced clock); unsynced/far-future is `400`; `dismiss` cancels | device + human |
| 28 | Tapping an `ha_event` action row makes Home Assistant receive `POST /api/events/<event>`; an automation can react | device + HA |
| 29 | `display_config` persists quiet hours / `tzOffsetMin` / theme schedule; quiet brightness and night theme apply at the window (prompt overrides, `set_brightness` wakes) | device + human |
| 30 | A `clock` row and the footer show local HH:MM (`dd-mmm-yy hh:mm am/pm`) from SNTP + `tzOffsetMin`; placeholder while unsynced | device + human |
| 31 | `device_status` reports `time`/`synced`/`tzOffsetMin`; `row_update` on timer/clock accepts `label` only | device |

Run with HA configured on the accepted unit (2026-12-06): **9** (`ha_states` returned
`sensor.niels_phone_battery_level` = `66`/`67`), **10** (`ha_call` toggled `light.desk_light`
off→on→off and the light was restored), **16** (`ha_config_get` reported `configured:true,
hasToken:true`, no token) and, in the v3 integration, **18** (`ha_scenes` returned a non-empty list
of real scenes) and **19** (slate/paper/contrast rendered and the PPM bytes differed, no reboot) pass.
**11**: the failure path (refused, timeout, non-2xx, empty/malformed body, `null` attributes) is
covered by host tests and returns a structured `503` with no reboot; the panel `—`/recovery rendering
was not re-checked visually. The first hardware call also surfaced and fixed **F14** (a stack
overflow), recorded in [`AUDIT.md`](AUDIT.md).

**M14 on the accepted unit (2026-12-26).** The release image was flashed (PR #10 build, then the
review-fix build, 1,533,632 B) and checked over WiFi: `tools/list` returns 21 tools (including
`display_config`), `device_status` reports `time`/`synced:true`/`tzOffsetMin` (device time within
2 s of host UTC), `/api/display` returned the defaults and `{"tzOffsetMin":60}` persisted across a
reboot, the cached "Office" screen (5 rows) restored, heap ~94–97 KB free / ~86–90 KB largest block.
**25 passed:** a device-generated event (an `ask` whose prompt left a tap → `answer`, `seq:1`,
`at:1798290813`) was returned by `events_get` after a hard reset, with `nextSeq:2` — the journal
replay is verified on hardware. **30 (visual part) passed:** the human confirmed the display on the
panel after the review-fix image (2026-12-26) — the footer date-time and clock-row rendering are
accepted on the glass (D10). **26–29 pending:** the timer sheet interactions, a scheduled `alert
{at}` firing, a real `ha_event` automation, and quiet-hours dimming / night-theme appearance are
covered by host tests, simulator references and the API surface where applicable, but need one
interactive/HA check.

## Known gaps and their resolution

Recorded so the delivered milestones are not overclaimed. Each row is now either **met**, an
**accepted decision**, or a **deferred** item.

| # | Gap | Status |
|---|---|---|
| G1 | Screen store was single-slot | **met** — two-slot write/read-back/NVS pointer (I6, F4) |
| G2 | HTTP/MCP use per-request `malloc` | **accepted** — bounded and checked; [D13](decisions/D13-bounded-transient-allocations.md) amends I3 |
| G3 | `ask` blocked an HTTP worker | **met** — async handler for `/api/ask`, `/api/ask/{id}/wait`, `events/wait` (I10, F3) and for the MCP `tools/call` `ask`/`wait_for_answer` path (F16) |
| G4 | `ha_call` args not charset-validated | **met** — `[a-z0-9_]+` / `[a-z0-9_.]+` validation + host tests (F1) |
| G5 | Brightness not persisted | **met** — NVS save/restore on both surfaces (F7) |
| G6 | Public `/` alias and unauthenticated `404` | **superseded** — three designed public routes; catch-all gated (D14, F6) |
| G7 | Bearer compare used `strcmp` | **met** — constant-time compare (F5) |
| G8 | No simulator / visual gate | **met** — `sim/` + `sim:check` in CI (F8) |
| G9 | Event ring is RAM-only | **met** — durable SPIFFS event journal with wall-clock `at`, `since` filter and `seq` continuity across reboot (D19, M14) |
| G10 | HA `attrs` unused / no any-entity read | **met** — fixed attribute subset + direct entity read (F10) |
| G11 | HA unconfigured on the accepted unit | **met** — configured and exercised on the accepted unit; the F14 crash found on the first call is fixed and re-verified |
| G12 | Offline/unknown value shows `-`, not an em dash `—` | **accepted deviation** — the baked Montserrat fonts lack the em dash; widening the font range costs flash (M10 known gap) |
| G13 | An MCP `tools/call` `ask` parks the single `esp_http_server` worker for up to 25 s | **met** — `mcp_post()` classifies the request once and clones only `tools/call` `ask`/`wait_for_answer` with `httpd_req_async_handler_begin()`, copying the id/arguments before the body is freed; a 6 KB task runs the unchanged tool and the shared `cyd_mcp_tool_response()` builds the same envelope. Every other method/tool stays synchronous, and a failed begin falls back to sync. Device-verified: `/health`, `tools/list` and `/debug/screen.ppm` (dev build) answered mid-ask, and a second ask was rejected in 0.28 s; 0.2.3 also caps waits to one at a time. [AUDIT.md](AUDIT.md) F16, [MCP-API.md](MCP-API.md) |
| G14 | `/debug/*` shipped in production firmware | **met** — `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS` (default `n`) compiles the handlers, gates and routes out; a release image registers none (F-2) |
| G15 | MCP heap guard bypassed by an escaped tool name | **met** — decoded-name re-check in `mcp.c` plus the parsed-name `503` in `mcp_post()`; host test with `screen\u005fset` (F-1) |
| G16 | Unbounded concurrent blocking waits | **met** — one atomic waiter slot; a second wait gets `503` (F-3) |
| G17 | `/health` fingerprinted the build to unauthenticated hosts | **met** — public body is `{ok,uptime}`; detail is behind the gate (F-5) |
| G18 | Secret scan missed a bare 32-hex device token | **met** — token-shape and exact-32-hex rules, hash/test-vector safe (F-6) |
| M2 | Every `row_update` wrote SPIFFS synchronously on the calling task | **met** — saves are content-classified; a value-only change coalesces into one bounded 4096 B copy written by a 1 s `esp_timer` off the LVGL task; structural changes write through; a load flushes first; the two-slot protocol is unchanged (I6, I17). 80 concurrent updates → 8 writes on device; 200 → 2 in the host policy sim |
| M3 | The 2 s heartbeat hashed heap/IP/SSID/HA URL, forcing a full screen rebuild every tick | **met** — the main signature hashes only the strip/badge (WiFi, HA); sheet-only data lives in the sheet (`ui_sig_logic.h`) |
| M7 | The open status sheet rebuilt on every model `rev` change, including row values it does not show | **met** — the sheet has its own rebuild signature and refreshes heap/uptime/rev in place while open |
| M8 | A failed bound-snapshot allocation in `ha_states` returned a valid empty array | **met** — distinct `-2` → `503 "out of memory reading bound entities"`; `-1` explicit path unchanged; host-tested |
| L7 | A fixed 448 B attribute budget could drop `min_temp`/`max_temp`/`target_temp_step` | **met** — formatted directly into the result; all 8 keys can appear (worst escaped ~386 B); host-tested |
| L6 | `status.attr` documented/helptext as polled when the poller ignores it | **met** — MCP-API and `help` say accepted but ignored; no polling change |
| H3 | Six idle static buffers (18,450 B) plus the 4 KB template capture were permanent DRAM | **met** — per-use checked heap, freed on every path; model OOM returns `ESP_ERR_NO_MEM` and 503; boot free heap +18.4 KB (I3) |

## Risks

| Risk | Mitigation |
|---|---|
| **DRAM too tight** (no PSRAM) | Delete the host protocol (~27 KB freed); fixed static buffers plus one bounded transient response buffer (D13); 8 rows max; measure boot `heap`/`free_block`; heap guard; fall back to 6 rows or the S3 variant. |
| **HTTPS to HA won't fit** | Require plain HTTP on the LAN (`curl -i http://<ha>:8123/api/` → `401`). If HA is TLS-only internally, stop and revisit (D04); `ha_config_set` rejects `https://`. |
| **MCP client rejects a plain-HTTP remote** | Document `npx -y mcp-remote http://<ip>/mcp` as the per-client bridge; it runs on the agent side, not in the product. |
| **Blocking waits stall the server** | Async handler for `ask`, `wait_for_answer` and `events/wait` on **both** the MCP and REST surfaces (F16); one pending prompt; 25 s cap. |
| **A response buffer cannot be allocated** | Replies stream (`tools/list` from rodata, a tool result through an emitter); a tool call's only allocation is its checked 4 KB result and failure is `500`/`-32603`, never a truncated reply; `free_block` is exposed and monitored. |
| **JSON parsing bugs** | In-place cursor with strict bounds; host tests exercise malformed, oversized and unknown-field input. |
| **Flash overflow** | Re-partition to 2.0 MB app; `-Os`; measure the image every build (currently 1,506,832 bytes / 0x16fe10, 28 % free). |
| **A value update is lost on a power cut** | Value-only saves coalesce on a 1 s timer (I6): up to ~1 s of `row_update` values can be lost, but the last written slot is always complete and a load flushes first. Structural changes write through. |
| **HA payload size** | Per-entity `/api/states/<entity>` only for polling; fixed 2 KB buffer; never the full dump. `ha_scenes` is the one on-demand exception: one fixed template, 4 KB capture, ≤48 scenes, never polled (D15). |
| **Watchdog reset during long work** | HA on its own 8 KB `ha_http` task with a bounded (4 s) timeout; never block the LVGL or HTTP worker with HA I/O; stagger the first poll after WiFi (F14). |
| **HA HTTP overflows a worker stack** | All HA I/O runs on the dedicated `ha_http` task, never the 6144-byte HTTP worker; the response body is captured through an event handler; every failure is a structured `503` (F14). |
| **Resistive touch accuracy drifts per board** | NVS calibration; log `down raw=… -> (x,y)`; never copy another board's ranges. |
| **An agent leaves a prompt unanswered** | Modal auto-dismisses 10 s after the last waiter gives up, and at 5 min; `device_status.pendingPrompt` is visible; LED escalation at 30 s. |
| **Secret leaks into a screen or log** | Parser has no credential field; HA token is write-only on the config API; CI secret scan; tokens read from NVS at use time (I9). |

## Out of scope / deferred

OTA updates; TLS server; mDNS (v1 — DHCP hostname + reservation instead, D08); SSDP/UPnP and custom UDP
beacons (deliberately skipped, D08); on-device PNG screenshots; audio/speaker; free-text input;
multi-agent sessions/screens; widget plug-ins; swipe/double-tap gestures; an always-on subscriber
implementation (the design allows one later; durable history and outbound events narrow it); icons
(text-only rows in v1 — revisit on a PSRAM board); a dev CLI. (Persistent event history moved from
deferred to delivered in M14.)

## Open items

1. **HA base URL + HA long-lived token** — configured on the accepted unit and the M5 checks were
   run (F14). Keep both out of the repository; they live only in NVS and the 0600 config files.
2. **Always-on subscriber?** If urgent alerts/`user_call` should wake an agent out of turn, name the
   host it runs on. Otherwise interaction stays in-turn, which is fully functional via `ask`.
3. **Contract questions** — the `rev` ownership, replaced-`ask` shape, `events/wait` timeout, alert
   tones, modal limits and HA-config ownership were decided during implementation; see
   [`MCP-API.md`](MCP-API.md#resolved-contract-questions-as-implemented). The remaining deviations
   are listed at [`MCP-API.md`](MCP-API.md#known-implementation-deviations).
