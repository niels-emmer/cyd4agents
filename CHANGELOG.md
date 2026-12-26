# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project
follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

_Nothing yet._

## [0.3.0] - 2026-12-26

**The NTP follow-ups (M14): durable, timestamped event history; timers; tap-fired HA events; quiet hours and a theme schedule; a clock row and footer date-time.** 12 row types, 21 tools, 27 simulator fixtures, 20 host test binaries.

### Added

- **Status-strip date-time.** The footer now shows the local date-time
  (`dd-mmm-yy hh:mm am/pm`, e.g. `26-Dec-26 01:51 pm`) between the connection dot and the screen
  name, sourced from the same SNTP clock and display-policy `tzOffsetMin` as the `clock` row
  (blank while the clock is unsynced; refreshed by the 1 Hz tick and only re-written when the
  minute changes). The right icon cluster is content-sized so the title keeps its room. New
  `footer-stress` simulator fixture (long title, offline, alert, date-time) plus re-rendered
  references for the new footer (27 fixtures in the suite).
- **`clock` row and wall-clock fields in `device_status` (D23).** A `clock` row
  (`{id, label?, showDate?}`, date line on by default) shows local `HH:MM` from SNTP plus the
  display policy `tzOffsetMin`, with a short date (`Sat 26 Dec`) when enabled, repainted once a
  second without bumping `rev`; it shows `--:--` and no date while the clock is unsynced.
  `device_status` now returns `time` (UTC epoch seconds, 0 unsynced), `synced` and `tzOffsetMin`.
  New simulator fixture `clock`; docs and help updated (12 row types).
- **Display policy: quiet hours and a day/night theme schedule (D22).** New `display_config` tool
  (21 tools now; `GET`/`POST /api/display`) stores a fixed UTC offset (`tzOffsetMin`), a local quiet
  window (`quietFrom`/`quietTo`, `quietBrightness`), and an optional `themeSchedule` with
  `dayTheme`/`nightTheme` in NVS. Applied from the 2 s heartbeat: quiet hours dim the backlight,
  the schedule overrides the rendered preset without touching the screen document's `theme`, and a
  pending prompt always shows at the user brightness. Everything defaults off; without a synced
  clock nothing changes. Pure rules in `display_policy_logic.h` (host-tested).
- **`ha_event` action: a tap fires a Home Assistant event (D21).** An action row with
  `{"kind":"ha_event","event":"cyd_trigger","data":"start_build"}` (event `[a-z0-9_]+` ≤ 24, data
  ≤ 40) POSTs `/api/events/<event>` with `{"data":"<text>"}` (or `{}`) through the existing HA
  worker queue, so an HA automation can react or wake an agent when the human taps the button. A
  failure raises the existing "Event failed" toast; `domain`/`service`/`entity` are rejected on
  this kind.
- **Timer rows (M14, D20).** A `timer` row (`{id, label, seconds}`) shows a countdown as `M:SS`
  (`H:MM:SS` from an hour); a tap opens a Start / Pause / Reset sheet. Each control emits a `timer`
  event (`start` / `pause` / `reset`); completion sets DONE, raises a non-sticky "Timer done" alert
  and appends a `timer_done` event within the 500 ms housekeeping tick. Runtime state is RAM-only
  (a reboot returns the timer to idle at its full duration), and a `screen_set` during a run stays
  a no-op. Simulator fixtures `timer` and `timer-modal` join the visual gate.
- **Scheduled alerts.** `alert` accepts `at` (UTC epoch seconds, at most 24 h ahead, requires a
  synchronised clock): the alert is reserved invisibly with its returned id and appears when the
  device wall clock reaches `at`, living `timeoutMs` from then; `dismiss` cancels it before or
  after. A time already due shows immediately; an unsynced clock or a far-future time is a `400`.
- **Durable, wall-clock-stamped event history (M14, D19).** Events now survive a reboot: the newest
  64 are appended to a SPIFFS journal (`/spiffs/events.log`, fixed 102-byte records), replayed at
  boot into the 16-entry RAM ring, and `seq` continues after the last stored event. Each event
  carries `at` (UTC epoch seconds, omitted while SNTP is unsynchronised) alongside `ts` (ms since
  boot). `events_get` (and `GET /api/events`) gains an optional `since` wall-clock filter and
  paginates with `more:true` / `nextSeq` when a reply cannot fit the 4 KB buffer. When the journal
  fills, the oldest 32 records are compacted away and counted in `dropped`.
- **Message rows open a full-content sheet (M13, D18).** A `message` row gains an accent tap arrow and
  is clickable: a whole-row tap opens a read-only modal with the sender and `YYYY-MM-DD HH:MM UTC`
  timestamp in the header, the complete untruncated text in a vertically scrollable wrapped body, and
  a close icon (a backdrop tap also closes). `/debug/click` opens it by row id and `message-close`
  dismisses it in development builds.
- **Device-stamped message timestamps.** `time/clock.c` starts SNTP (`pool.ntp.org`) once WiFi has an IP;
  `cyd_clock_epoch()` reports 0 until the clock is plausible. `message` rows carry a
  device-owned `ts` (UTC epoch seconds): stamped when sender/text change, preserved for unchanged
  content (idempotent `screen_set`/`screen_edit` and `screen_get` round-trips), preserved across an
  offline reboot restore, and re-stamped by `row_update {value}`. `screen_get` writes `ts`, the parser
  accepts it, and other row types reject it. `npm run sim:check` gains the `message-modal` fixture
  and the message/dashboard/degree references pick up the tap arrow.

### Changed

- **Event-journal appends run off the LVGL task (D24, I17).** Review fix: `cyd_events_add` wrote
  the SPIFFS journal synchronously, and tap handlers call it on the renderer task (a flash write,
  plus a full-file compaction every 65th event). It now writes only the RAM ring; the 500 ms
  housekeeping tick flushes un-journaled events (and compacts) through `cyd_events_flush`, and
  `events_get` merges un-flushed ring events so reads stay immediate. A power cut loses at most the
  last ~500 ms (≤ 16 events). The housekeeping task starts after the journal replay at boot.
- **Review hardening.** `cyd_ui_set_status` copies under the LVGL lock (the 1 Hz clock/footer tick
  reads `s_status.tz_offset_min`); the theme override repaints immediately instead of relying on
  heartbeat ordering; `row_update {on}` is rejected on timer/clock rows too; a pause tap at a
  timer's deadline no longer swallows `timer_done`; `/api/events` rejects `after`/`since` values
  that overflow `strtol`; the events tick stack is 4096 B; compaction closes the old journal handle
  before its remove-fallback; `cyd_display_policy_set` rejects an equal quiet window.

### Fixed

- **`row_update {value}` on a message row patches the canonical `text`.** It previously stored the
  patched string only in the row's runtime `value` alias, so `screen_get` and the cached screen kept
  the old text while the display showed the new one. Now `text` is updated in place, `ts` is
  re-stamped, and a reboot keeps both together.

## [0.2.8] - 2026-12-09

A visual release. The climate row's title now leads with an accent-coloured dot, matching the status
row's leading marker. No route, tool, limit, screen field or wire shape changed, and there is no
memory or behaviour change; the tool count stays 20.

### Changed

- **The climate row title leads with a dot.** The row renders the same 8×8 circular dot the status row
  already carries, followed by the label in one flex group (6 px gap, vertically centred on the 18 px
  label). The dot uses the theme **accent**, not the status row's `tone` colour: green on a climate
  card would read as "online", while accent matches the row's target value and arrow and marks it as
  the climate category / interactive target.
- **A ball rather than a thermometer glyph.** LVGL 9.6's stock symbol set has no thermometer —
  `LV_SYMBOL_TINT` is a water droplet and `LV_SYMBOL_CHARGE` a lightning bolt — and a real glyph would
  need a custom bitmap, which the no-PSRAM / no-bitmap UI rules exclude. The dot is the honest
  fallback.
- **`build_title_group()` extracted.** The dot+label group is now one helper in `ui.c`; the climate row
  is its first caller, so another row type can adopt the same treatment in one line. Only the climate
  row is restyled. The dot clears `LV_OBJ_FLAG_CLICKABLE`, so a tap still opens the thermostat sheet.

### Tests

- `npm run sim:check`: 22 fixtures; only the `dashboard` and `climate` references moved (615 and
  1,137 pixels, confined to the climate row), `climate-modal` is unchanged. Host tests, docs links and
  the secret scan are unchanged and clean.

## [0.2.7] - 2026-12-08

Memory and persistence pass. No route, tool, limit or wire shape changed beyond the documented
`ha_states` OOM semantics; the tool count stays 20.

### Changed

- **Idle static buffers moved to checked heap (H3).** The boot restore cache (4 KB), the PPM capture
  chunk (6 KB), the model write scratch `cyd_screen_t` (5,808 B), the serial provisioning buffers
  (2,402 B) and the 4 KB scene/entity template capture are now per-use checked allocations freed on
  every path — 22,546 B of permanent DRAM freed. On the release image boot free heap rose by 18,368 B
  and the largest free block by 16 KB; idle free heap is ~105–108 KB / 94 KB block.
- **`row_update` writes are coalesced (M2).** The store classifies each save: a structural change
  writes through; a value-only change is kept in a bounded 4096 B copy and written by a 1 s
  `esp_timer` off the LVGL task. A load flushes a pending document first. The two-slot
  write/read-back/NVS-pointer protocol (I6) is unchanged; the worst-case data-loss window on a power
  cut is about one second. 80 concurrent `row_update`s cost **8** flash writes on device (200 → **2**
  in the host policy sim) instead of one per call.
- **Redraw signature trimmed (M3/M7).** The 2 s heartbeat no longer hashes heap, uptime, SSID, IP or
  HA URL, so a static screen is not rebuilt every tick; the open status sheet has its own rebuild
  signature and refreshes heap/free-block/uptime/rev in place, and `rev` no longer forces a sheet
  rebuild.
- **`ha_states` OOM is no longer an empty array (M8).** A failed bound-entity snapshot now returns a
  distinct `503 "out of memory reading bound entities"`; the explicit-entity `-1` path is unchanged.
- **`ha_states` attributes have no fixed intermediate budget (L7).** The state entry is formatted
  directly into the result, so all eight attributes can be returned together; a max-length
  `friendly_name` + `unit` no longer crowds out the climate set.
- **`status` row `attr` contract corrected (L6).** `docs/MCP-API.md` and the `help` row text now say
  a `status` row's `attr` is accepted but ignored by the poller (only `multi_status` items poll
  `attr`). No polling code changed.

### Fixed

- A model write-path allocation failure (`screen_set`/`screen_edit`) now answers `503`
  (`ESP_ERR_NO_MEM` → `CYD_API_UNAVAILABLE`) instead of `400`, and leaves the live screen untouched;
  every other rejection stays `400`.

### Tests

- `tests/test_model_oom.c` (write-path allocation failure leaves the live screen intact),
  `tests/test_store.c` (document classification, write policy, burst write count), and
  `tests/test_ui_logic.c` (signature inputs) added/extended; `tests/test_ha.c` and
  `tests/test_api_device.c` cover the `-2` OOM path. 16 binaries / 1,559 checks / 0 failures; 22
  simulator fixtures, 0 pixels differ.

## [0.2.6] - 2026-12-08

Entity release: a tenth row type makes the panel a generic Home Assistant remote — any light, cover,
lock, media player, vacuum, scene, select or number becomes a row whose tap opens the right controls —
and a 20th tool discovers real entity ids so an agent can build that screen without guessing. Built on
the 0.2.5 base plus the tap-path async HA dispatch (D17/I16), which every new sheet action uses.

### Added

- **`entity` row type.** `{id,label,entity,domain?,options?,min?,max?,step?}` renders a label, the live
  state and an arrow. The domain is inferred from the entity prefix and must be one of `light`,
  `switch`, `fan`, `cover`, `lock`, `media_player`, `vacuum`, `scene`, `select`, `input_select`,
  `number`, `input_number`; `climate` keeps its own row and is rejected here. The poller keeps the
  state current inside the existing ≤ 8-entity budget and colours it (`on`/`open`/`unlocked`/
  `playing`/`cleaning` → ok; `off`/`closed`/`locked`/`docked` → muted; `unavailable`/`unknown` → err).
- **Entity action sheet.** A tap opens a modal whose buttons come from one fixed table
  (`model/entity.c`): `light`/`switch`/`fan` On/Off, `cover` Open/Stop/Close, `lock` Lock/Unlock,
  `media_player` Play-Pause/Next/Previous, `vacuum` Start/Pause/Dock, `scene` Activate,
  `select`/`input_select` one button per option (1–4), and `number`/`input_number` a `-`/`+` stepper
  over the row's `min`/`max`/`step`. Every action writes the row optimistically and queues
  `cyd_ha_call_async()`, so the LVGL task never waits on HA; a failure raises a deferred toast and the
  poller reconciles.
- **`ha_entities {domain,limit?}` (20th tool).** Lists every entity in one whitelisted domain through
  one fixed, caller-input-free `POST /api/template` per domain (4 KB capture, ≤ 48 entries), returning
  `[{entity,name,state}]`. REST mirror: `GET /api/ha/entities?domain=&limit=`. An unsupported domain is
  `400` before any request; unreachable HA is `503`.
- **Tests and fixtures.** `tests/test_entity.c` proves the domain whitelist/inference, the action →
  service table, tone mapping, number stepping and service bodies; the model tests cover parse,
  validation and round-trip; `test_ha.c` covers the discovery parser/bounds and the entity poll.
  `sim/` renders an entity-row screen and the media, select and number sheets against fresh
  references.

### Changed

- **`tools/list` and discovery advertise 20 tools** (one `CYD_MCP_TOOL_COUNT`), and the on-device
  `help` guide documents the tenth row type and `ha_entities`.
- **The entity/home-assistant templates share one 4 KB capture buffer** instead of one per template
  (`ha_scenes` + `ha_entities`), keeping the extra tool's DRAM cost at zero.

### Fixed

- **A tap no longer freezes the panel when Home Assistant is slow (H2).** The LVGL task used to make
  the HA request itself, so one unresponsive endpoint stalled rendering for seconds and the 10 KB
  LVGL stack was one large local away from a watchdog reset. Every UI-initiated call — toggle,
  stepper, action, scene, thermostat Apply and every entity-sheet button — now validates in place,
  queues a small job to the HA worker through `cyd_ha_call_async()`, writes the row optimistically
  and returns to the render loop; a failure raises a deferred toast and the poller reconciles
  ([D17](docs/decisions/D17-tap-ha-dispatch-off-lvgl-task.md), [I16](docs/INVARIANTS.md)).
- **Queued taps survive concurrent traffic.** The tap queue and the worker share one bounded 8 KB
  stack and a fixed four-job FIFO, so a burst of taps is dropped with an explicit toast instead of
  growing an allocation.

## [0.2.5] - 2026-12-07

Boot and onboarding release: a board with no stored WiFi credentials no longer resets in a loop, and
the browser flasher opens on the two steps a new owner needs — flash, then configure — side by side on
a desktop and stacked on a phone. The firmware is untouched by the onboarding change.

### Fixed

- **Unprovisioned boot loop (F17).** A board with no stored WiFi credentials (fresh, NVS-erased, or
  mid-onboarding before the setup form's line landed) rebooted every ~2.6 s: logo → cached screen →
  white flash → logo. `esp_netif_init()` and the default event loop were created inside
  `cyd_wifi_start()` *after* the credential check, so lwIP was absent, yet `cyd_httpd_start()` still
  started the server, whose first `socket()` call asserted in `tcpip_send_msg_wait_sem` ("invalid
  mbox") and aborted — `rst:0xc (SW_CPU_RESET)`, not a brownout. The stack now comes up unconditionally
  and once via `cyd_net_init()` (called first in `app_main()`, idempotent inside `cyd_wifi_start()`),
  `cyd_httpd_start()` refuses with a logged error instead of opening a socket without it, and the HA
  poller starts only when the station did (I15). Verified on the reference unit: an NVS-erased board
  and a blank-SPIFFS board each boot once and stay up 60 s+ with a flat heap; credentials that cannot
  associate keep the server up through the 2/4/8/16/30 s backoff with no reset. Host coverage:
  `tests/test_status_wifi.c` pins the boot-order rule.

### Changed

- **Two-step browser onboarding.** The flasher page now opens on the whole job: **Step 1 — Flash**
  (the esp-web-tools install button, version line and erase notes) and **Step 2 — Configure** (the
  WiFi / Home Assistant / device-token form and its *Provision over USB* button) sit in one flow behind
  a numbered step rail, side by side at desktop widths and stacked on a phone. A finished install
  flips the step states to *Flashed* / *Next* and scrolls to the form with the cursor in the SSID
  field; a *Next: configure the board* button under the install card does the same for anyone the
  auto-advance misses. The screenshot, build guide, checklist, terminal reference and FAQ move below
  the flow. Token generation, the `CYDPROV` write and the connection card (IP, MCP URL, copyable token,
  snippets and QR) are unchanged.

## [0.2.4] - 2026-12-07

Onboarding release: the browser flasher now generates a device token and ends with a connection card
(IP, MCP URL, copyable token, agent snippets and a local QR code), and the board announces the DHCP
hostname `cyd4agents` so it is findable on the LAN. Still no mDNS, no cloud service and no host at
runtime.

### Added

- **Browser onboarding connection card and QR.** The setup form at `docs/flasher/` generates a 32-hex
  device token with `crypto.getRandomValues` on load (a **Regenerate** button makes another, and the
  field still accepts 16–64 hex or empty for the firmware's one-time printed token). After the
  `provisioned …` acknowledgement it keeps the serial port open through the reboot, captures
  `joined "<ssid>" ip=<ip>`, and renders a connection card with the IP, the MCP URL, the token with
  **Copy**, Claude Code and `mcpServers` snippets, and a locally rendered QR code for the MCP URL.
  `?demo=1` renders the card with sample values for layout checks and screenshots. The token is never
  logged, stored, placed in a URL or included in the QR, and the QR library
  (`qrcode-generator@1.4.4`, MIT) is vendored so the page makes no runtime network call. This is a
  documentation/flasher change only — the firmware is untouched.
- **DHCP hostname `cyd4agents` for LAN discovery.** `wifi.c` sets the STA netif hostname (DHCP option
  12) before the station starts, so the router lease shows `cyd4agents` and `cyd4agents.lan` resolves
  where the router registers leases in local DNS; a reservation on MAC `78:1c:3c:2c:62:e4` keeps the
  address stable. `device_status` and the public `/.well-known/mcp.json` now expose `hostname`, and the
  device status sheet shows it beside the IP. This is discovery **without mDNS**: `espressif/mdns` was
  measured at ~50 KB static DRAM, which would consume the post-D16 ~85 KB idle / ~55–59 KB block
  recovery, so D08 is revised to a DHCP hostname plus reservation (SSDP/UPnP and UDP beacons are
  deliberately skipped). The console IP remains the fallback.

## [0.2.3] - 2026-12-07

Memory and hardening release: LVGL draws from the ESP-IDF heap instead of a fixed 64 KB pool, lifting
idle free heap to about **85 KB** (from ~40 KB in 0.2.2), and the security quick wins ship with the
development `/debug/*` endpoints compiled out of release images.

### Changed

- **LVGL now allocates from the ESP-IDF heap instead of a fixed 64 KB pool.** LVGL 9.6's default
  built-in allocator reserved `CONFIG_LV_MEM_SIZE=65536` in `.bss` for a ~5 KB working set. Setting
  `CONFIG_LV_USE_CLIB_MALLOC=y` (built-in off) returns that DRAM to the server: on the accepted unit
  idle heap rose from 40,132/29,696 bytes free/largest-block (0.2.2) to 85,324/59,392, with an 8-row
  screen still at 81–83 KB free. The heap-guard floors are unchanged (12 KB/6 KB). Verified on
  hardware: 19 tools, `tools/list`, `help`, `screen_set`/`screen_edit`/`row_update`, all three themes,
  the `ask` modal, live HA and °C units, no reboot. See
  [D16](docs/decisions/D16-lvgl-clib-malloc.md).

### Security

- **`/debug/*` is compiled out of release builds.** `GET /debug/screen.ppm` and `POST /debug/click`
  are now behind `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS` (default `n` in `firmware/sdkconfig.defaults`).
  A release image registers neither route, so a token holder can no longer replay a tap, trigger an
  HA action, answer the device's own `ask`, or dump the framebuffer. A development build opts in via
  `Kconfig` (see `docs/DEVELOPMENT.md`); `/debug/click` was the consent-model hole.
- **The MCP heap guard cannot be bypassed with an escaped tool name.** `mcp.c` re-checks
  `cyd_tool_is_heavy()` and `cyd_heap_guard_admit()` on the **decoded** name, so `screen\u005fset`
  is guarded exactly like `screen_set`; `mcp_post()` also returns the structured
  `503 {"error":"insufficient memory (heap guard)"}`. Host-tested with the escaped name.
- **At most one blocking wait runs at a time.** `ask`, `wait_for_answer` and `/api/events/wait` take
  one atomic waiter slot before cloning the request; a second concurrent wait gets
  `503 {"error":"another blocking wait is in progress"}` instead of another 6 KB task.
- **`/health` no longer fingerprints the device.** The public body is `{"ok":true,"uptime":N}`;
  firmware version, IP, heap and WiFi state are available only behind the bearer gate
  (`device_status`), while `/.well-known/mcp.json` remains the discovery document.
- **The secret scan covers the device token.** `npm run check:secrets` now flags `Bearer <16-64 hex>`,
  a `device_token` field and any bare exactly-32-hex string, with hash and test-vector false positives
  excluded.

## [0.2.2] - 2026-12-07

Reliability release: edit a screen one row at a time, correct UTF-8 for JSON `\u` escapes, and a
transport that streams its replies so a fragmented heap can no longer break `tools/list`.

### Added

- **`screen_edit`: change a screen one row at a time.** The new tool (and `POST /api/screen/edit` on
  the REST mirror) takes `{title?, theme?, clear?, set?: [row], delete?: [id]}`, inserts or replaces
  rows by `id`, deletes ids and can clear the rows; a `set` entry uses the same row shape and limits as
  `screen_set` (max 8 rows, unique ids). Apply order is fixed — `clear`, `delete`, `set`, then
  `title`/`theme` — and a document whose result equals the current screen is a no-op: no `rev` bump, no
  rebuild, no SPIFFS write. It exists because `esp_http_server` answers **any**
  `Transfer-Encoding: chunked` request with `501`, so a client that chunks bodies above ~975 bytes
  cannot post a whole screen while one row always fits. `tools/list` now advertises **19** tools;
  `help`, `docs/MCP-API.md` and the README document the new tool and the chunked limitation.

### Fixed

- **JSON `\uXXXX` escapes decode to UTF-8 instead of `?`.** `json.c` replaced every code point above
  `0x7F` with a question mark, so a screen document whose units were JSON-escaped rendered `?C` while
  the same document sent as raw UTF-8 rendered `°C`. `\u00b0` now emits `C2 B0` (and `\u2022` emits
  `E2 80 A2`), a surrogate pair decodes to one 4-byte code point, malformed or truncated hex and a
  lone surrogate are rejected, and a code point that does not fit the output buffer is dropped whole
  rather than half-written. Raw UTF-8 passthrough is unchanged. A new `degree` simulator fixture
  renders `°C` and `•` from escapes.
- **A fragmented heap no longer breaks `tools/list` or a tool call.** The transport used to allocate a
  16 KB response buffer per request (`mcp_post`, `run_tool`); a unit that reported a 7424-byte largest
  free block could not satisfy it, so listing the tools or posting a screen failed. `tools/list` is now
  streamed straight from the static listing (no allocation at all) and a `tools/call` streams its
  envelope and escaped result, leaving the 4 KB tool-result buffer as the only allocation. `RESP_MAX`
  is 4 KB, a screen save reuses that buffer instead of allocating a second one, and the heap-guard
  floors moved from 24 KB/18 KB to 12 KB/6 KB to match. `tools/list`, `help`, `screen_set`,
  `screen_edit` and the REST mirror all work from a ~7 KB block now.

### Known limitation

- **Chunked request bodies are still refused with `501`.** `esp_http_server` has no chunk decoder, and
  this release does not add one. A client that switches to `Transfer-Encoding: chunked` above ~975
  bytes must use `screen_edit` for a small change instead of `screen_set`; `Content-Length` bodies up
  to 4 KB work unchanged.

## [0.2.1] - 2026-12-07

Guidance release: the on-device `help` tool now carries the complete row-type reference, so an agent
can ask the device what it can draw without reading a doc. The browser setup form and refreshed
screenshots shipped with 0.2.0 are unchanged.

### Added

- **Full 9-row-type table in `help section=rows`.** One line per type — `status`, `action`, `toggle`,
  `stepper`, `divider`, `climate`, `multi_status`, `scene_bar`, `message` — shaped
  `name | fields | what a tap does`, with the shared id/label/value limits, title ≤ 32 and the
  screen ≤ 3072 / request ≤ 4096-byte ceilings. The rows guide is ~2.1 KB, inside the 4096-byte MCP
  tool-result buffer; `section=all` now points at `rows` instead of repeating the table, the `help`
  tool description and input schema advertise the section, and an unknown section still falls back
  to `all`.
- **Host test for every `help` section.** Each section is built through `cyd_api_call()` into the
  same 4096-byte buffer an MCP tool result uses, and checked for fit, the expected unescaped JSON
  shape and the two-byte `\n` convention, plus every row type name and tap behaviour in `rows`.

## [0.2.0]

Second release: everything since 0.1.0 plus **browser-based setup** — the flash page can hand the
device its WiFi credentials and tokens over the serial line, so a new board needs no terminal.

### Added

- **Browser-based setup over serial (`CYDPROV <json>`).** One line carries any subset of
  `{"ssid", "password", "ha_url", "ha_token", "device_token"}`; spaces in an SSID or passphrase are
  finally expressible because the payload is JSON, not a space-separated line. The device validates
  every field (SSID ≤ 32, password ≤ 64, plain-HTTP URL ≤ 96, HA token ≤ 512, device token 16–64 hex),
  stores each through the same NVS path as the legacy lines, prints a non-secret acknowledgement
  (`provisioned wifi=<0/1> ha=<0/1> token=<0/1>`) and restarts so the browser can read the boot log.
  `CYDRESTART` reboots on demand. The console line buffer grew from 256 to 1024 bytes, because a HA
  JWT alone is ~200 characters and a full document overflowed it. `CYDWIFI`, `CYDHA` and `CYDTOKEN`
  still work unchanged.
- **HA token ceiling raised to 512 characters** across serial, `ha_config_set` and `POST /api/ha/config`.
- **Dashboard row types.** `climate` (current/target temperature, unit and min/max/step, filled by the
  HA poller), `multi_status` (up to three label/value cells, with entity/attr-bound values polled),
  `scene_bar` (up to four scene buttons) and `message` (sender + two-line text). The parser, validator
  and writer round-trip all four through `screen_get`; the existing rows are unchanged.
- **Richer Home Assistant polling.** The poller now fills `climate` rows and entity/attr-bound
  `multi_status` items within the same ≤ 8-entity budget, without bumping `rev` on unchanged values.
  `cyd_ha_connected()` reflects the most recent HA HTTP call (states, service call, scenes or poll).
- **`device_status` fields.** `ssid`, `uptimeSec` and `haUrl` (the HA token is still never returned).
- **Dashboard rendering.** The four dashboard rows now render with the existing themes and the symbol
  font: `climate` (label, current and target temperature, a ▶ affordance), `multi_status` (up to three
  label-above-value cells with thin dividers and tone colours), `scene_bar` (up to four equal
  short-label buttons with pressed feedback) and `message` (12 px sender-accent + text, two lines with
  ellipsis). Tapping a climate row opens a thermostat sheet (−/＋ clamped to the entity range,
  Cancel/Apply); Apply calls `climate.set_temperature` and updates the target optimistically.
- **Device status sheet.** Tapping the bottom-right status-strip cluster opens a sheet with SSID, IP,
  firmware, uptime, free heap/largest block, HA status and URL, screen revision and pending prompt.
  Close and a backdrop tap dismiss it; the HA token is never shown.
- **Transient toast.** A short bottom toast reports a failed scene or thermostat call.
- **Setup form on the flasher page.** After flashing, the page can write the board's WiFi
  credentials, Home Assistant URL and token, and device token itself: a form sends one `CYDPROV` line
  over the same Web Serial connection, resends it until the board acknowledges
  (`provisioned wifi=<0/1> ha=<0/1> token=<0/1>`) and reports which groups were stored. Validation
  mirrors the firmware limits and runs before a port is opened; nothing is uploaded. The serial
  console instructions remain as a "prefer a terminal?" alternative.
- **Refreshed screenshots.** The README hero and the flasher page now show one screen holding every
  dashboard row (status, climate, three-cell status, four-button scene bar, message), rendered from
  the firmware's own UI code. The classic-rows screen is linked from the README instead of leading it.

### Changed

- **`screen_set` is idempotent.** Posting a document equal to the current screen (ignoring `rev`) no
  longer bumps `rev` or rebuilds the UI.
- **HA attribute subset.** `ha_states` now also returns `min_temp`, `max_temp` and `target_temp_step`.

### Fixed

- **The 2 s heartbeat no longer redraws a static screen.** `cyd_ui_sync()` is gated by a change
  signature covering the model revision, the status strip, prompt/alert/presence and open sheets, so a
  static screen (including a message row) does not flicker while the periodic heap/WiFi update still
  lands whenever a value actually changes.
- **`row_update` on a message row** changes the displayed text in place, with no rebuild and no row
  height change.

## [0.1.0]

First release: the v1 device, implemented and hardware-accepted.

### Added

- **Row screen model.** A screen is a title and up to eight typed rows (`status`, `action`, `toggle`,
  `stepper`, `divider`); the firmware owns every rectangle, and an agent sends geometry-free values
  only. `row_update` patches a single row in place so a polled sensor does not flicker.
- **Three theme presets.** `slate` (default), `paper` and `contrast`, selected per screen with
  `theme` and persisted with it.
- **MCP server and REST mirror.** JSON-RPC 2.0 over stateless `POST /mcp` (protocol `2025-06-18`)
  with **18 self-describing tools**, each with a description and input schema, plus a thin REST
  mirror under `/api/*`. One bearer gate protects everything except the three designed public
  routes (`/health`, `/`, `/.well-known/mcp.json`).
- **Interaction.** `ask` modals answered by touch, blocking waits that run off the HTTP worker,
  alerts as a banner, and a 16-entry event ring with monotonic sequence numbers and presence.
- **Home Assistant.** Per-entity state polling with recovery and backoff, validated service calls,
  scene listing through one fixed template request, and HA configured at runtime without a reflash.
- **Persistence.** A two-slot SPIFFS screen cache with an NVS slot pointer (torn writes keep the
  previous screen), plus WiFi credentials, the HA token, the device API token and backlight level in
  NVS. The cached screen renders on boot before the network starts.
- **Serial provisioning.** `CYDWIFI`, `CYDHA` and `CYDTOKEN` lines on the 115200 console, with a
  generated device API token on first boot when none is set.
- **Host simulator.** A device-free LVGL renderer that compiles the firmware's own model and UI and
  pixel-diffs every fixture against committed references (`npm run sim` / `npm run sim:check`); the
  README screenshots are simulator renders.
- **Verification gates.** Host tests for the pure modules, a docs link/anchor/decision-index check, a
  secret scan, and a firmware build kept separate and run on demand.

### Notes

- **No OTA.** Updates are USB-only; the 4 MB flash is partitioned as a 2.0 MB app plus ~1.94 MB
  SPIFFS, with no `ota_*` slots and no network update path.
- Plain HTTP is a deliberate LAN-only decision (no PSRAM for TLS). Do not expose the device to the
  internet.
