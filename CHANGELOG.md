# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project
follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

### Added

- **`screen_edit`: change a screen one row at a time.** The new tool (and
  `POST /api/screen/edit` on the REST mirror) takes
  `{title?, theme?, clear?, set?: [row], delete?: [id]}`, inserts or replaces rows by `id`, deletes
  ids and can clear the rows; a `set` entry uses the same row shape and limits as `screen_set` (max 8
  rows, unique ids). Apply order is fixed — `clear`, `delete`, `set`, then `title`/`theme` — and a
  document whose result equals the current screen is a no-op: no `rev` bump, no rebuild, no SPIFFS
  write. It exists because `esp_http_server` answers **any** `Transfer-Encoding: chunked` request
  with `501`, so a client that chunks bodies above ~975 bytes cannot post a whole screen while one
  row always fits. `tools/list` now advertises **19** tools; `help`, `docs/MCP-API.md` and the README
  document the new tool and the chunked limitation.
- **Setup form on the flasher page.** After flashing, the page can now write the board's WiFi
  credentials, Home Assistant URL and token, and device token itself: a form sends one `CYDPROV` line
  over the same Web Serial connection, resends it until the board acknowledges
  (`provisioned wifi=<0/1> ha=<0/1> token=<0/1>`) and reports which groups were stored. Validation
  mirrors the firmware limits and runs before a port is opened; nothing is uploaded. The serial
  console instructions remain as a "prefer a terminal?" alternative.
- **Refreshed screenshots.** The README hero and the flasher page now show one screen holding every
  dashboard row (status, climate, three-cell status, four-button scene bar, message), rendered from
  the firmware's own UI code. The classic-rows screen is linked from the README instead of leading it.

### Fixed

- **JSON `\uXXXX` escapes decode to UTF-8 instead of `?`.** `json.c` replaced every code point above
  `0x7F` with a question mark, so a screen document whose units were JSON-escaped rendered `?C` while
  the same document sent as raw UTF-8 rendered `°C`. `\u00b0` now emits `C2 B0` (and `\u2022` emits
  `E2 80 A2`), a surrogate pair decodes to one 4-byte code point, malformed or truncated hex and a
  lone surrogate are rejected, and a code point that does not fit the output buffer is dropped whole
  rather than half-written. Raw UTF-8 passthrough is unchanged. A new `degree` simulator fixture
  renders `°C` and `•` from escapes.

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
