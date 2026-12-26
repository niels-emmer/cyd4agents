# D23 — A `clock` row and wall-clock fields in `device_status`

**Date:** 2026-12-26 · **Status:** accepted

## Context

SNTP gives the device the wall clock, but nothing displayed the time unless an agent pushed a
`status` row over and over, and an agent had no way to ask the device what time it thought it was.
A desk panel with no agent attached should be a correct clock, and the clock should agree with the
quiet-hours policy's local time (same SNTP epoch, same UTC offset) instead of being a second source
of truth.

## Decision

1. **New row type `clock`**: `{id, label?, showDate?}`. `label` is optional (a bare clock is valid);
   `showDate` defaults to `true` and controls the short date line (`Sat 26 Dec`). Other row fields
   are rejected, as for the other typed rows. `showDate` is document content (in `row_payload_equal`
   and the writer), so a `screen_set` that flips it is a real change.
2. **Rendering**: the left column shows the label and date line, the right shows the local
   `HH:MM`. The value is computed from `cyd_clock_epoch()` + the display policy's `tzOffsetMin`
   (passed to the UI through `cyd_ui_status_t`), repainted once a second by the existing 1 Hz LVGL
   timer without touching the model or bumping `rev`. While SNTP has not synced it shows `--:--`
   and no date — the same honesty rule as `message.ts` (never a made-up time). Pure formatters
   `cyd_ui_format_hhmm` / `cyd_ui_format_clock_date` live in `ui_logic.h` and are host-tested.
3. **`device_status` gains `time`** (UTC epoch seconds, 0 while unsynced), **`synced`** (boolean) and
   **`tzOffsetMin`** (the display policy offset), so an agent can read the device's wall clock and
   convert to the panel's local time without guessing. No new tool or route.

## Why

- The immediate payoff of the SNTP client: a correct clock with no agent and no HA, and the date
  line makes the quiet-hours / theme schedule legible ("why is it dark? — it's 23:10").
- One time source: the clock row and the quiet-hours window use the same epoch and offset.

## Rejected alternatives

- **A `status` row updated by an agent every minute.** Wasteful, and stale exactly when no agent is
  around; also the device already knows the time.
- **Local timezone names/DST.** Same reasoning as D22: a fixed offset via the display policy; DST
  shifts the displayed time by an hour until the offset is updated.
- **Seconds or a ticking seconds hand.** A 1 Hz repaint of `HH:MM` is enough; seconds would cause
  needless redraws for no information a desk clock needs.

## Consequences

- One more row type (12 total); help, schema and docs updated in the same change.
- `device_status`'s JSON grows by three fields (still well inside the 4 KB result buffer).
- A new simulator fixture `clock` (with a fixed `epoch` so the rendered reference is deterministic)
  makes 26 fixtures.
- The time shown depends on SNTP: a spoofed NTP reply changes the display only (same accepted
  boundary as D18; no security decision uses the clock).
