# D17 — Tap-path Home Assistant calls run off the LVGL task on a bounded queue

**Date:** 2026-12-07
**Status:** accepted — fixes H2 from the 0.2.2 architecture review

## Context

Every UI tap that calls Home Assistant — `toggle`, an HA `action`/`ha_scene` row, a `stepper`, a
`scene_bar` button and the thermostat Apply — called `cyd_ha_call()` **synchronously inside the LVGL
event callback while the LVGL port lock was held**. `cyd_ha_call()` blocks on a semaphore until the
8 KB `ha_http` worker's `esp_http_client` request completes, and that client timeout is
`HA_TIMEOUT_MS = 4000` (a black-holed host can hold connect longer). With HA down or slow, the whole
UI — rendering, touch and the status strip — froze for **at least 4 s per tap**. The optimistic model
update happened before the call, but the toggle's own `cyd_ui_sync()` ran after it returned, so the
screen did not even reflect the tap until HA answered.

The MCP/REST surfaces (`ha_call`, `ha_states`, `ha_scenes`) run on the `esp_http_server` worker or an
async task, not the LVGL task, and may legitimately block for the request's duration.

## Decision

UI-originated HA service calls go through a new `cyd_ha_call_async()`, which:

1. validates the components and copies the intended call (path + body + optional failure toast) into
   a **fixed-size, self-contained job**;
2. posts it, non-blocking, to a **bounded FIFO** of depth 4 drained by the **existing 8 KB `ha_http`
   worker**;
3. returns immediately, so the tap handler keeps the LVGL lock only for local work.

The optimistic model update and the event-ring tap record still happen before dispatch. A transport
failure is reported asynchronously by the worker through `cyd_ui_toast_async()`, which defers the
toast to the LVGL task; the poller reconciles the displayed value on its next pass. The blocking
`cyd_ha_call()` is kept unchanged for the MCP/REST tool paths.

## Why

- **No UI stall.** The LVGL lock is never held across `esp_http_client`. HA being unreachable no
  longer freezes touch, rendering or the status strip.
- **No lifetime hazard.** The job owns every string, so an agent replacing the screen — or a row being
  deleted — while the action is queued cannot dangle a pointer into `cyd_model_t`.
- **Ordering preserved.** One queue, one worker, FIFO: taps reach HA in the order they were made.
- **No new task or stack.** The existing 8 KB `ha_http` worker already serialises HA traffic.
- **Predictable overload.** Depth 4 with fixed jobs keeps DRAM bounded; a full queue drops the newest
  tap with a log line instead of blocking the LVGL task or growing without limit.

Blocking callers remain serialised by `s_lock` and share one completion semaphore, so the tool path's
semantics and `503` mapping are unchanged. Because dispatch does not take `s_lock`, a tap can never
wait behind an in-flight network request.

## Rejected alternatives

- **A dedicated async worker task.** Another 8 KB stack for the same serialised I/O; the existing
  worker already owns the HTTP stack.
- **`lv_async_call` from the tap and do HA there.** Still blocks the LVGL task.
- **An unbounded or heap-per-action queue.** Fixed jobs and a small bound keep DRAM predictable and
  make overload explicit rather than a hidden stall.
- **Making `cyd_ha_call` itself non-blocking.** It would break the tool path's synchronous result and
  status-code contract.

## Consequences

- Toggle/action/step/scene/climate failures now surface as a toast a moment later instead of freezing
  first. The 19 tools and every `/api/ha/*` response shape are unchanged.
- The queue storage is about 2.8 KB of heap (4 × ~700 B job), allocated once when the HA worker
  starts. This is well inside the post-D16 headroom and is not a per-tap allocation.
- A tap that cannot be queued (queue full, worker creation failed) logs and returns; for a scene it
  also toasts immediately. The poller remains the source of truth.
- Host coverage: `tests/test_ha.c` proves enqueue performs no HTTP, the FIFO bound is enforced, the
  dispatched body matches the synchronous path, and a failure maps to the caller's toast.

## Verification

Device pass on the reference unit: taps work with real HA; pointing HA at a non-routable host leaves
the UI responsive (a second `/debug/click` and `/health` answer within ~1 s instead of after ≥4 s)
and the failure is reported; restoring the endpoint returns `ha:true`; no reboot, 19 tools, dashboard
intact. Recorded in the 0.2.6 notes.
