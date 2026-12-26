# D19 — Events are a durable, timestamped journal (not a RAM-only ring)

**Date:** 2026-12-26 · **Status:** accepted; item 2's synchronous append is amended by
[D24](D24-journal-flush-off-lvgl-task.md) (flushed from the housekeeping tick, I17) · **Supersedes:** the RAM-only deviation recorded under
[G9](../PLAN.md#known-gaps-and-their-resolution) and the "event ring is RAM-only" consequence of
[D05](D05-interaction-is-blocking-ask-plus-event-ring.md) (the interaction model itself is unchanged).

## Context

`events_get` read a 16-entry RAM ring whose `seq` restarted at 1 on every boot and whose `ts` was
milliseconds since boot. The agreement was "esp_display is a display and touch surface on the LAN";
Yet in practice a human taps while no agent holds a call open, and once the device reboots (or 16
events pass), that tap is gone. With SNTP in place the device also knows the wall clock, so a tap can
be stamped truthfully and recovered later: "the human answered *yes* at 08:04 while you were away".

## Decision

1. Every event carries **`at`** (UTC epoch seconds) stamped when it is added; `at` is omitted while
   the clock is unsynchronised — the same honesty rule as `message.ts`. `ts` (ms since boot) stays.
2. Events are appended to a small **SPIFFS journal** (`/spiffs/events.log`): a 16-byte header (magic
   `CYDLOG1`, little-endian `dropped` count, little-endian `last_seq`, 4 reserved bytes) followed by
   fixed **102-byte** records, up to **64** (`events/event_log.c`). Appends are synchronous because
   events are human-paced; the record is written first and `last_seq` stamped after, and on boot
   (`cyd_events_log_enable`) the journal is streamed back into the 16-entry RAM ring with `seq`
   continuing after the highest seq the records **or** the header carry — so a partially unreadable
   journal does not renumber events back to 1. A failed append is logged and leaves the event in the
   ring for `events_get` to merge.
3. When the journal is full, the oldest records are **compacted** away (the newest 32 kept + the new
   record) via a temp file + rename (an atomic replace where SPIFFS supports it; only if rename over
   the existing file fails does it fall back to remove + rename); the evicted count is added to
   `dropped` and persisted in the header. A failed compaction keeps the previous journal readable and
   retries on the next event. The 16-entry ring stays as the hot copy and the fallback when SPIFFS is
   unavailable (then ring overflow still counts `dropped`). SPIFFS mounts with `max_files = 4` so the
   two screen slots and the journal's old+temp handles can coexist.
4. `events_get` gains **`since`** (wall-clock filter, inclusive, skips events without `at`) and a
   **durable-history** view: it streams the journal plus any ring events newer than the journal's last
   record (deduplicated by `seq`), never caching the history in RAM (SPIFFS is read on demand).
5. Replies are **paginated** by the 4 KB buffer: a truncation sets `"more":true` and returns
   `nextSeq` = the last emitted `seq` (the cursor is exclusive), so the client calls again with
   `afterSeq=nextSeq`. A complete reply keeps the old meaning of `nextSeq` (the device's next seq).
   If not even the first matching event fits, the tool returns a buffer error rather than a `more`
   cursor that cannot advance.
6. The REST query parameters `after` and `since` are parsed as plain non-negative decimal integers
   before they are formatted into the tool arguments; anything else is a `400`, so raw query text is
   never interpolated into JSON.

## Why

- The two real failures were silent: a tap fell out of the 16-entry window, and every reboot reset
  the cursor. Both now have an answer an agent can read without a host daemon.
- Wall-clock `at` is only meaningful because SNTP exists; without it the field is simply absent.
- Reading the journal on demand costs **no permanent RAM** (no 6.4 KB in-RAM history), consistent
  with the H3 direction. The only new static state is a path string and three counters.
- Fixed binary records avoid escaping/framing bugs and make decode validation (NUL inside every
  field) trivial and host-testable; stdio works on both the SPIFFS VFS and the host tests.

## Rejected alternatives

- **A larger RAM ring (e.g. 64 entries).** 64 × ~106 B ≈ 6.8 KB of permanent DRAM, against the
  no-PSRAM budget, and still lost on reboot.
- **NVS blob for history.** NVS is for small keys; rewriting a blob on every tap costs wear and
  cannot append.
- **JSON-lines file.** Escaping, line splitting and partial-line handling for no benefit over fixed
  records.
- **Persisting inside `cyd_events_add` with a deferred timer.** Adds a queue/timer for writes that
  are already rare; a synchronous append keeps the journal and ring in agreement for `events_get`.

## Consequences

- `/spiffs/events.log` is new stored data: up to 64 events (row id, kind, data, timestamps) —
  authored by the device, never a secret (screen data is already on SPIFFS, I9 unaffected). It is
  cleared if SPIFFS is reformatted; a torn or foreign file is ignored and rewritten on the next
  append (history loss, never corruption).
- A power cut during compaction is atomic where SPIFFS replaces on rename; on a filesystem that
  refuses rename-over-existing, the remove + rename fallback has a short window where the journal is
  absent. In every case the header is validated before any record is trusted, so a torn file is
  ignored (and rewritten on the next append), never misread.
- `events_get` performs a file read while holding the events lock; the file is ≤ ~6.6 KB and events
  are human-paced, so this is bounded and short (a few tens of ms worst case on SPIFFS).
- SPIFFS wear: every event appends synchronously and every 65th event rewrites the file; at human
  pace this is negligible, but an agent looping `user_call`-style taps would accelerate wear.
- The event history is still **unattributed** (no actor field) and not tamper-evident; the accepted
  risk in the threat model is narrowed from "no history at all" to "history without an actor".
- `dropped` now counts journal eviction (or ring overflow without a journal), not every ring wrap.
