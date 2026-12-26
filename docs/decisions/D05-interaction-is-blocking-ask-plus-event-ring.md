# D05 — Interaction is a blocking `ask` + `wait_for_answer` + an event ring

**Date:** 2026-12-06 · **Status:** accepted; item 3 (RAM-only ring) superseded by
[D19](D19-event-journal.md) — events are now a durable, wall-clock-stamped SPIFFS journal

## Context

An agent needs a human answer. Current MCP clients are request/response: a tool call either returns a
value or times out. There is no reliable, standard way for a device to push a question into a live
agent session, and the device cannot afford a persistent stream (D03).

The panel also needs attention alerts and a record of taps, including taps that happen when no agent
is listening.

## Decision

Interaction has three pieces:

1. **`ask`** — a blocking tool call. It shows a modal with 1–4 options, waits on a semaphore, and
   returns the tapped option **in the same call**. The per-call window is ≤ 25 s. On timeout it
   returns `{promptId, timeout:true}` and the prompt stays pending. It parks via
   `httpd_req_async_handler_begin()` (implemented; see
   [`PLAN.md`](../PLAN.md#known-gaps-and-their-resolution) and AUDIT F3).
2. **`wait_for_answer` / `cancel_prompt`** — continue or dismiss a pending prompt. A prompt lives at
   most 5 minutes, then auto-cancels. There is **one** pending prompt; a new `ask` replaces it.
3. **An event ring of 16** — every tap (toggle, stepper, action, answer, `user_call`) appends
   `{seq, ts, row, kind, data}`. `events_get {afterSeq}` reads it; overflow drops the oldest and
   counts `dropped`. The ring is RAM-only, so “durable” means **within a boot**, not across a reboot.

`alert` is separate: a banner for attention, not a question.

## Why

- **In-turn is the reliable path for today's clients.** A blocking call works with every MCP client
  that can wait 25 s; no subscriber, no push channel, no session affinity.
- **Timeout is not failure.** The prompt remains on screen, so a human who takes 40 s can still
  answer via `wait_for_answer`; the alternative (a vanished question) is the worst outcome.
- **One prompt matches the hardware.** A 320×240 modal cannot present two questions, and a queue
  would let stale questions ambush the human.
- **The ring decouples taps from agents.** A tap is recorded even when no agent is connected, and an
  always-on subscriber can be added later by polling `events_get` — no protocol change.
- **Bounded memory.** 16 entries of ~60 bytes and one prompt is a fixed, small cost.

## Rejected alternatives

- **Fire-and-forget only (tap goes into a queue, agent polls).** The agent cannot reliably get an
  answer inside its turn, which is the main use case.
- **SSE/push to the agent.** The device cannot hold streams (D03), and clients do not uniformly
  support server-initiated questions.
- **Multiple pending prompts / a queue.** The UI cannot present them; the human would answer a stale
  one.
- **Persistent event history (flash/SQLite).** Flash wear, a schema and a migration path, for a
  history nobody has asked to keep across reboots.
- **A separate notification service on a host.** Reintroduces the host daemon (D01) and is not
  needed for in-turn asks.

## Consequences

- Out-of-turn `alert` and `user_call` reach an agent **only when something polls**. This is an honest
  limit, documented in [`MCP-API.md`](../MCP-API.md) and [`ARCHITECTURE.md`](../ARCHITECTURE.md).
- Clients must allow ≥ 30 s for a call that can block 25 s.
- Replacing a pending prompt must resolve the old call with a distinct outcome; v1 uses
  `{"promptId":<id>,"replaced":true}` (see
  [`MCP-API.md`](../MCP-API.md#resolved-contract-questions-as-implemented)).
- The plan uses the word “durable” for the ring; it is durable within a boot only. Event persistence
  across reboot is deferred.
</content>
