# D21 — `ha_event` action: a tap fires a Home Assistant event

**Date:** 2026-12-26 · **Status:** accepted · **Narrows:** the "always-on subscriber" open item
(the device can now wake an agent, via HA, without one holding a call open)

## Context

The device could only answer an agent that already held a call open: an `ask` blocks for ≤ 25 s,
and a tap while no agent is listening lands in the event journal for a later `events_get`. There
was no way for the panel itself to start an agent-side reaction. Home Assistant is already
connected (plain-HTTP REST, long-lived token in NVS, one fixed host), and HA has a built-in event
bus: `POST /api/events/<event_type>` fires an event an automation can subscribe to. That is a
zero-config wake channel — no new URL, no new credential, no new outbound host.

## Decision

1. A new action kind **`ha_event`**: `{"kind":"ha_event","event":"cyd_trigger","data":"start_build"}`.
   `event` is required, ≤ 24 chars, `[a-z0-9_]+` (HA's event-name charset; it becomes a URL path).
   `data` is the existing optional action data (≤ 40 chars). `domain`/`service`/`entity` are
   rejected on an `ha_event` action (the parser refuses fields the kind does not own).
2. A tap on the action row fires **`POST /api/events/<event>`** with body `{"data":"<text>"}` (the
   text JSON-escaped) or `{}` when `data` is empty, through the existing HA worker queue
   (`cyd_ha_event_async`, same bounded FIFO, same non-blocking tap path as `cyd_ha_call_async`).
   A queue/config failure raises the existing "Event failed" toast; a transport failure raises the
   deferred toast from the HA worker. The tap event is appended to the journal as before (kind
   `tap`, data = the event name).
3. An HA automation decides what the event means (notify, run a script, call an agent webhook). The
   device does not know who listens or retry beyond the single request.

## Why

- It inverts the interaction in the direction the project lacked: human tap → HA event →
  automation → agent, with no host daemon and no new credential.
- Reusing HA's event API keeps the outbound surface to the one already-trusted LAN endpoint and
  token; the caller cannot choose a URL, only a validated event name and a 40-char payload.
- It composes with the durable journal and timers: a `timer_done` or `user_call` moment can be
  acted on by an automation that itself wakes an agent.

## Rejected alternatives

- **A configurable device webhook URL in NVS.** New configuration, new validation surface, a second
  outbound host, and a URL that could point anywhere; HA is already the integration bus.
- **Letting the device call an agent endpoint directly.** Requires knowing the agent's address and
  auth; out of scope for an MCU with no TLS.
- **A new row type.** It is an action row with one more kind, like `ha` and `ha_scene`.

## Consequences

- Action rows / screen documents gain one enum value; host tests cover parse, charset/field
  validation, object-`data` rejection and writer round-trip, and the HA double verifies the
  URL/body (including JSON escaping of quotes/backslashes/control characters) and error codes.
- Downgrading after an agent has written an `ha_event` row fails until the row is removed: older
  firmware rejects the unknown kind, the normal cost of a new enum value.
- The outbound request uses the configured HA URL and token and fires an authenticated event from
  the device's own HA identity. HA-side permissions and automations are the authorization layer;
  the device adds no bypass (same stance as D04).
- No UI change, no new fixture (an `ha_event` action row renders like every action row).
