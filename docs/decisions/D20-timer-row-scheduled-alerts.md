# D20 — A `timer` row and scheduled `alert {at}` move waiting onto the device

**Date:** 2026-12-26 · **Status:** accepted

## Context

The only way an agent could "remind the human in ten minutes" was to hold an `ask` open (capped at
25 s) and then poll, or to call `alert` at the moment it wanted it shown. Both keep the agent in the
loop for a job the device can do itself now that it has a monotonic clock and SNTP wall time. A desk
panel also wants an at-a-glance countdown (tea, a build, a Pomodoro) that the human can start, pause
and reset with a tap and that needs no agent at all.

## Decision

1. **New row type `timer`**: `{id, label, seconds}` with `seconds` in 1..86400. Runtime state
   (`IDLE` / `RUNNING` / `PAUSED` / `DONE`, remaining ms, monotonic deadline ms) lives in the row
   struct, mutated by `cyd_model_timer_control()` (START / PAUSE / RESET) and
   `cyd_model_timer_tick()`, both pure and host-tested. The configured `seconds` is the document
   field; `screen_get` writes only `seconds`, and `cyd_model_screen_equal` ignores the runtime state,
   so a `screen_set` during a running timer is still a no-op.
2. **Runtime state is RAM-only.** A reboot returns every timer to IDLE at its full duration; no
   flash write is spent on a countdown and no stale deadline can fire after a power cut.
3. **Completion is device-owned.** The 500 ms housekeeping tick completes a running timer at its
   deadline: state DONE, a non-sticky `ok` alert ("Timer done", 6 s) and a `timer_done` event
   (data: the label). A tap on the row opens a sheet with Start / Pause / Reset; each control emits
   a `timer` event whose data is `start` / `pause` / `reset`. An LVGL 1 Hz timer repaints running
   countdowns from the snapshot without touching the model or bumping `rev`.
4. **`alert` gains an optional `at`** (UTC epoch seconds, ≤ 24 h ahead). The alert slot is reserved
   and its id returned immediately, but it stays invisible (not in `cyd_alerts_active`, not in the
   strip/badge/banner) until the wall clock reaches `at`, then lives `timeoutMs` from there.
   `dismiss` cancels it before or after it appears. A time already due shows now; `at` without a
   synchronised clock is a `400`; more than 24 h ahead is a `400`.

## Why

- It removes the agent from the loop for the most common long wait, and it makes the panel useful
  with no agent and no HA at all.
- Keeping the runtime state out of the persisted document avoids a stale `ends_at` resurrecting a
  timer after a power cut, and keeps `screen_set` idempotent.
- A scheduled alert is the same banner the human already knows, not a new notification surface, and
  it is bounded (24 h, RAM-only) because the board has no battery-backed RTC: after a power cut the
  schedule is gone, which is honest rather than firing a reminder at the wrong time.

## Rejected alternatives

- **Persist the running deadline in the screen document.** Needs a device-clock check on every
  parse, writes flash on every start, and produces a "timer expired 3 days ago" alert after a long
  power-off.
- **A generic `at` on every row update.** Wider surface for one use case; the timer row covers the
  interactive case and `alert {at}` the one-shot reminder.
- **Let a timer completion call HA / a webhook.** Out of scope here; the `timer_done` event and the
  alert are enough for an agent polling `events_get` (and a later outbound action can reuse them).

## Consequences

- One more row type (11 total). Host tests cover parse/validate/write, the state machine, the
  no-op rule and completion; two simulator fixtures (`timer`, `timer-modal`) cover the row and sheet.
- Timer state is lost on reboot by design (silently: no event is emitted for the reset); scheduled
  alerts are lost on reboot and probably fire up to 500 ms late (the housekeeping tick). A
  `screen_set` during a run is a no-op and does not reset the timer; `row_update` on a timer row
  accepts `label` only, and a `timer` event is emitted only when a control actually changes state.
- `alert` ids may now refer to a not-yet-visible slot; the 4-slot cap counts scheduled alerts too
  (a new alert evicts the oldest visible expiring one first, then the earliest scheduled one).
- SNTP remains display/UX metadata only: a spoofed clock can shift when a scheduled alert or
  timer-completion alert appears, not any security decision (threat model unchanged in kind).
