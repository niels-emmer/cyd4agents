# D22 — Display policy: quiet hours and a day/night theme schedule

**Date:** 2026-12-26 · **Status:** accepted

## Context

A desk or bedside panel glows in the dark and keeps one visual preset all day. With SNTP the device
knows the wall clock, so it can dim itself and switch presets on a local-time schedule without an
agent or HA automation involved — the "self-contained" promise applies to the display's own
behaviour too. The device has no timezone database: SNTP is UTC.

## Decision

1. **A persisted display policy**, all fields off by default (an unconfigured device behaves as
   before): `tzOffsetMin` (-720..840, a fixed offset from UTC), `quiet` + `quietFrom`/`quietTo`
   (local `HH:MM`, `[from, to)`, wrapping past midnight), `quietBrightness` (0..100),
   `themeSchedule` with `dayTheme`/`nightTheme` (`slate|paper|contrast`). Stored in NVS
   (`cyd` namespace, keys `tz_min`, `dq_on`, `dq_from`, `dq_to`, `dq_bri`, `th_sched`, `th_day`,
   `th_night`).
2. **One tool + REST mirror**: `display_config` (`GET`/`POST /api/display`). Empty arguments read
   the policy; any field sets it and the resulting policy is returned. `quietFrom`/`quietTo` come in
   pairs and enable quiet hours; `quiet:true` alone enables the stored window (the `22:00`–`07:00`
   default on a fresh device, echoed back); `quiet:false` disables them while keeping the stored
   window. A field present with the wrong JSON type is a `400`, never a silent no-op. It is device
   configuration, so it is documented as human-intent (like `ha_config_set`); the set path writes
   NVS, so it is in the heap-guarded heavy-tool list. Tool count becomes 21 (`CYD_MCP_TOOL_COUNT`).
3. **Applied from the 2 s heartbeat** (`cyd_display_policy_apply`): with a synchronised clock, the
   local minute is computed from the UTC epoch + `tzOffsetMin`; inside the quiet window the
   backlight is set to `quietBrightness`, otherwise to the user's persisted brightness
   (`set_brightness`, cached so a steady tick does no I/O). A **pending prompt overrides quiet** and
   shows at the user brightness, so an `ask` is never hidden on a dark screen; an explicit
   `set_brightness` during quiet hours wakes the panel to the new brightness for the rest of that
   window (cleared when the window ends); alerts at quiet time are shown at quiet brightness. With
   `themeSchedule` the renderer uses `nightTheme` during the quiet window (when quiet is enabled)
   and `dayTheme` otherwise, via a UI theme override (`cyd_ui_set_theme_override`, which takes the
   LVGL lock itself) that leaves the screen document's `theme` untouched and is applied only while
   the clock is synced. Shared policy/cache state is guarded by one mutex (the heartbeat and HTTP
   worker both reach it).
4. Pure rules live in `display_policy_logic.h` (HH:MM parse/format, local minute, quiet window,
   theme override, brightness) and are host-tested; the NVS/apply layer is `display/policy.c`.

## Why

- A panel that dims itself at night and reads well by day is the single most requested behaviour of
  an ambient display, and it costs no agent involvement.
- Keeping the policy out of the screen document means an agent replacing the screen (or a
  `screen_get` round-trip) cannot wipe quiet hours.
- Overriding only the rendered theme — not the model's `theme` — keeps `screen_get`/`rev` semantics
  untouched and makes the change reversible the moment the clock leaves the window.

## Rejected alternatives

- **A tzdata/IANA timezone name.** No room for a timezone database on the board. A fixed offset is
  honest and small; DST shifts the window by an hour twice a year unless the agent/HA updates
  `tzOffsetMin` (documented).
- **Piggyback on `screen_set`/`set_brightness`.** Would let a screen push wipe the policy, or overload
  an existing tool's contract.
- **Let HA drive quiet hours with automations calling `set_brightness`/`screen_set`.** Loses the
  self-contained behaviour and flickers the model revision; the device already knows the time.

## Consequences

- Tool count 20 → 21; `tools/list`, discovery, help strings and docs updated; `display_config` is
  heap-guarded (its set path writes NVS; no network).
- Two NVS-backed knobs now compete for the backlight; the user's persisted percent always wins
  outside quiet hours because the policy caches it (`cyd_display_policy_note_brightness` from
  `set_brightness`). A window boundary can be up to the 2 s heartbeat tick late. NVS writes are
  best-effort (like the brightness key): an error leaves the in-RAM policy and the previously
  committed entries untouched. On load an empty window (`from == to`) is treated as disabled so a
  corrupt store never exposes a policy the API would reject.
- The backlight is PWM, not a panel power-off: `quietBrightness: 0` blanks the glow but the panel
  keeps rendering (no burn-in protection claimed).
- A spoofed NTP time can shift when quiet hours start (same accepted SNTP trust boundary as D18);
  no security decision uses the clock.
