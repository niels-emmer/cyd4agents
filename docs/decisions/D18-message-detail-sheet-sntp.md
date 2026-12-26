# D18 — Message rows open a full-text detail sheet, timestamped by the device via SNTP

**Date:** 2026-12-26
**Status:** accepted

## Context

A `message` row is the panel's note from an agent: a 16-character sender and up to 120 characters
of text rendered as a 12 px two-line preview with an ellipsis. Everything past two lines was simply
unreachable on the device. There was also no timestamp on a note, and the board has no
battery-backed RTC, so a time had to come from somewhere the device owns.

The request: tapping the truncated line opens a dialog with the entire content, a sender/timestamp
header, a close control, and scrolling if the content needs it.

## Decision

1. **Tappable message row → read-only detail sheet.** `message` rows join the clickable row types
   (with an accent tap arrow). `cyd_ui_open_message_modal()` opens a snapshot sheet: header with
   sender and `YYYY-MM-DD HH:MM UTC`, full text in a vertically scrollable wrapped body, a
   `LV_SYMBOL_CLOSE` icon button (`min_target` square), and backdrop-tap close. An open sheet follows
   the row: `do_sync` refreshes the snapshot and rebuilds when a `row_update` changes its text or
   timestamp. `/debug/click` opens it by row id and `message-close` dismisses it (development builds
   only).
2. **Device-owned `ts`.** `cyd_message_t` gains `uint32_t ts` (Unix epoch seconds UTC; 0 = unset).
   `screen_get` writes it, the parser accepts it for round-trips, and the model stamps it:
   - a new or changed (sender/text/value) message gets `cyd_clock_epoch()` when the clock is synced;
   - an unchanged message keeps the timestamp it already had, so `screen_set`/`screen_edit`
     idempotence and `screen_get` round-trips stay no-ops;
   - with no synced clock (offline boot restore), a parsed/cached `ts` is preserved and a new row
     stays 0;
   - `row_update {value}` changes the displayed text and re-stamps;
   - `ts` is rejected on every other row type.
3. **SNTP wall clock.** A new `time/clock.c` starts `esp_netif_sntp` (`pool.ntp.org`, startup delay
   disabled in `sdkconfig.defaults`) once the WiFi station actually has an IP (an idempotent call
   from `refresh_status()` in the heartbeat loop, so the first request does not race DHCP and wait for
   a retry interval). `cyd_clock_epoch()` returns `time(NULL)` once it is ≥ 2024-01-01, else 0.
   Formatting is a pure UTC civil-date conversion in `ui_logic.h` (no `localtime`/TZ state),
   host-tested.

## Why

- **The full content becomes reachable** without changing the row's compact preview or the 8-row
  layout, and the tap affordance matches the climate/entity sheets.
- **The device owns the time it displays.** An agent-supplied timestamp can be wrong or stale, and
  the device already persists the screen; stamping on the device keeps `screen_get` honest.
- **UTC avoids inventing a timezone.** There is no location/timezone configuration on the device;
  labelling the header `UTC` is unambiguous. A future timezone setting can change only the
  formatter.
- **Unchanged content never churns `rev`.** Preserving the existing timestamp is what keeps
  `screen_set` idempotent and `row_update` value-only coalescing intact.
- **NEEDS_NETWORK is explicit.** Offline behaviour is honest: no timestamp, not uptime dressed up
  as wall time. Message timestamps are the only feature that needs outbound UDP 123.

## Rejected alternatives

- **Agent-supplied `timestamp` string** (e.g. `"14:32"`): the device would display a value it cannot
  verify and an agent could omit; also no persistence truth. `ts` remains accepted for round-trips
  but is not authoritative when the device clock is synced.
- **Uptime-relative "set 3m ago"**: not a wall-clock timestamp, resets on reboot, and the stored
  screen has no monotonic uptime across boots.
- **Adding a local timezone setting**: no configuration surface exists; UTC labelled is simpler and
  correct.
- **Alert-banner body expansion**: scope was the message/note row only; alerts already display
  title/body and are not truncated prose.

## Consequences

- `message` rows now carry `ts` in `screen_get` (≈ 15 extra JSON bytes when set; limits unchanged).
  A message row now has a tap arrow, so the message/dashboard/degree reference images changed and a
  `message-modal` fixture was added (23 fixtures).
- `firmware/main/CMakeLists.txt` adds `time/clock.c`; host tests and the simulator link the clock
  stub in `tests/stubs/stubs.c` (default epoch 0, tests drive it with `stub_set_epoch`).
- A device without network (or before the first SNTP reply) shows no timestamp; nothing blocks on
  sync and the clock check is a cheap `time()` call at model mutation time only. Starting SNTP after
  DHCP means the first sync normally lands within a heartbeat tick of joining rather than after a
  failed pre-DHCP attempt's retry interval.
- `row_update {value}` on a `message` row is consistent with the global `value` limit (≤ 24 chars);
  a longer rewrite uses `screen_edit` `set`. The patch updates canonical `text` rather than only the
  runtime `value` alias, so `screen_get` and the cached screen keep the patched text with its `ts`.
- Flash image grows slightly: release `cyd4agents.bin` is **1,513,120 B** (0x1716a0, 28 % of the
  2 MB app partition free); heap on the accepted unit stayed healthy (94,600 B free / 73,728 B block
  at uptime 25 s after a screen edit).
- `ts` is display metadata only; it is not a credential and adds no trust boundary.

## Verification

- Host: 16 test binaries / 1,611 checks / 0 failures, including the message timestamp stamping /
  preservation / offline-restore / row-type rejection cases and the UTC civil-date formatter;
  `sim:check` passes 23 fixtures (new `message-modal`; `message`, `dashboard` and `degree`
  references updated for the tap arrow).
- Device (dev build, `/debug/click` + `/debug/screen.ppm`): a `screen_edit` set a 117-character note
  and stamped `ts` equal to the host's UTC epoch; an identical re-post was `changed:false` with the
  same `ts`; a `row_update {value}` re-stamped; tapping the row opened the sheet and the captured PPM
  showed sender, `2026-12-26 08:04 UTC`, the full text (not the two-line ellipsis) and the close
  icon; `message-close` returned to the dashboard. The release image returned 404 on `/debug/*`, and
  the cached `ts` (1798272303) survived the flash/reboot.
