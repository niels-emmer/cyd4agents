# D24 — Journal appends are flushed off the LVGL task (amends D19, restores I17)

**Date:** 2026-12-26 · **Status:** accepted · **Amends:** [D19](D19-event-journal.md) item 2
(synchronous journal append in `cyd_events_add`)

## Context

The M14 review found a regression against [I17](../INVARIANTS.md): `cyd_events_add()` appended each
event to the SPIFFS journal synchronously, and tap handlers (`app.c` actions, `ui.c` `user_call`,
prompt answers) call it on the **LVGL task**. A journal append is a flash write — and every 65th
event compacts the file (rewrite ~6.6 KB, remove/rename) — so a tap could stall the renderer for a
flash program/erase (the I17 rationale: "a flash erase/program is a long, unpredictable stall").
D19 chose synchronous appends for simplicity, but did not account for the LVGL caller.

## Decision

1. `cyd_events_add()` writes **only the RAM ring** (and stamps `seq`/`ts_ms`/`at`); it never touches
   SPIFFS.
2. `cyd_events_flush()` appends every ring event whose `seq` is above the last journaled `seq`
   (`s_journal_seq`, initialised from the journal header/replay) in `seq` order, stopping on the
   first failure. The 500 ms housekeeping tick (`events.c` tick task) calls it once per tick, so the
   write — and any compaction — runs on that task, never on the LVGL task (I17 restored).
3. `events_get` already merges ring events newer than the journal's last record (`seq` dedup), so
   reads are immediate: an event added through a tap is visible before the next flush.
4. Durability window: a power cut can lose at most the last ~500 ms of events (≤ 16). The 16-entry
   ring is the staging buffer, so a pathological burst of more than 16 events within one 500 ms tick
   keeps the newest 16 in RAM only; no human tap path and no agent tool path produces that rate
   (timer completions are capped at 8 rows, a prompt event is single).
5. A failing append is retried on the next tick; the failure warning is rate-limited to once per
   10 s so a broken/full journal cannot flood the console.

## Why

- Restores the invariant that flash writes never run on the renderer task, without adding a task or
  a queue (DRAM budget) and without losing the immediate read path (the ring merge was already there
  for pagination and dedup).
- A ≤ 500 ms durability window is the same trade the screen store already makes for coalesced value
  writes (I6, 1 s).

## Rejected alternatives

- **Keep synchronous appends and carve out an exception in I17.** An SPIFFS write plus periodic
  compaction on the LVGL task risks a visible freeze or the task watchdog for a human tap; the
  invariant exists for exactly this case.
- **A dedicated journal task or heap queue.** Costs a task stack / queue DRAM to move the same
  bytes; the housekeeping tick task already exists and runs every 500 ms.
- **Flush on ring wrap from `cyd_events_add`.** Reintroduces the LVGL write on the one path that
  must not have it; the burst bound above is the honest cost instead.

## Consequences

- `cyd_events_flush()` is public in `events.h` and called by the host tests after adds (the tests
  simulate ticks); a check proves an event is readable but not yet journaled before the flush.
- D19's "appends are synchronous" sentence is superseded by items 1–4 here; the record format,
  replay, pagination and compaction logic are unchanged.
- `docs/MCP-API.md` "Durable history", `INVARIANTS.md` I5/I17, `DEBUGGING.md` and `ARCHITECTURE.md`
  now describe the deferred flush and the ~500 ms window.
