# D06 — One shared screen, last-writer-wins

**Date:** 2026-12-06 · **Status:** accepted

## Context

More than one agent may be connected at once (a coding agent, a chat assistant, a script). The device
has one physical panel, one screen model and a 4 KB request budget. It could give each agent its own
screen and let the human switch, or it could share one.

## Decision

**One screen, one revision counter, last-writer-wins.** `screen_set` replaces the screen regardless
of who wrote it; `row_update` patches whatever row id exists. There are no per-agent screens,
sessions, owners or locks. The event ring is shared and readable by all.

## Why

- **One panel, one truth.** A human looking at the device sees one screen; per-agent screens would
  require a switcher UI, a session table and an ownership model on a 320×240 display.
- **State is the expensive thing.** Each extra screen is another `cyd_screen_t` (~2 KB) plus widgets;
  the DRAM budget cannot hold several.
- **Last-writer-wins is predictable.** The most recent write is what is shown; there is no lock to
  deadlock, no owner to disappear and leave the screen frozen, and no lease to expire.
- **Concurrency is already bounded.** One pending prompt (D05) and one screen mean the interesting
  conflicts are small and resolvable by simply writing again.

## Rejected alternatives

- **Per-agent screens with a switcher.** Multiplies state, needs UI affordances and a routing rule,
  and the human still cannot see two at once.
- **Ownership/locking (a lease per screen).** A crashed agent would hold the lock; expiry and
  takeover rules add failure modes for no benefit on a single-user device.
- **Merging row sets from multiple writers.** Semantically meaningless (whose “Living” row wins?) and
  impossible to bound.
- **Read-modify-write with a revision check (`If-Match`).** A nice HTTP idea, but the product wants
  “show this now”; rejecting a write because another agent changed a row would make the panel stale.

## Consequences

- Agents can stomp each other's screens. This is documented, not prevented; an agent that cares can
  read `screen_get` first, but there is no guarantee.
- There is no attribution on the screen. `presence` is a status line, not ownership.
- Multi-agent sessions/screens remain deferred; adding them requires a superseding decision and a
  real answer to the DRAM and UI questions.
- The revision is global and monotonic, so a client can detect that *someone* wrote, not *who*.
</content>
