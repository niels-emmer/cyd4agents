# D15 — `ha_scenes` lists all scenes through one fixed template

**Date:** 2026-12-06
**Status:** accepted — amends I11 for on-demand scene listing

## Context

`ha_scenes` originally returned only the `ha_scene` action rows present in the current screen: a
reflection of the model, with no Home Assistant call. That cannot answer the real question an agent
asks — "what scenes exist that I could put on the panel?" — because the device cannot know HA's scene
set without asking HA.

I11 forbids template and dump endpoints because they are unbounded and do not fit the 2 KB polling
buffer. That rule exists for the **poller**, which must never fetch a large body on a timer.

## Decision

`ha_scenes` performs one **on-demand** `POST /api/template` with a single **fixed** compile-time body:

```
{% for s in states.scene %}{{ s.entity_id }}|{{ s.name }}\n{% endfor %}
```

- **No caller input** reaches the template. The body is a constant; the only request fields are HA's
  own header and this literal body, so there is no template-injection surface.
- The response is captured into a **fixed 4 KB static buffer** and parsed line by line. At most
  **48 scenes** are returned; a line that is empty, lacks `|`, has an invalid entity id, or was cut
  off by the capped capture is skipped. A single entry that cannot fit is skipped, never truncated
  into invalid JSON.
- `name` is JSON-escaped. A transport failure, non-2xx, or malformed body is a structured `503`; an
  empty `200` body is a valid empty list. `503` (not `[]`) is returned when HA is unconfigured or
  unreachable, so "no scenes" is never confused with "HA down".
- This is the **only** template call and it is only ever made when an agent calls `ha_scenes`. The
  bound-row poller is unchanged: it keeps using per-entity `GET /api/states/<entity>` (I11).

## Why

Listing every scene is a discovery operation, not a poll. It is bounded (one fixed body, one 4 KB
capture, a 48-item cap) and runs only on demand, so it does not add heap pressure at rest or on a
timer. A fixed server-side template is the smallest way to read `states.scene` without the full
`/api/states` dump.

## Rejected alternatives

- **Only the screen's `ha_scene` rows** (the old behaviour). Cannot discover scenes; an agent would
  have to guess entity ids. This was the defect the change fixes.
- **A caller-supplied template or query.** Reintroduces an injection surface and an unbounded body;
  the caller already has the `scene.*` entity ids once `ha_scenes` lists them, and `ha_call` can act
  on any of them.
- **The full `/api/states` dump.** Far larger than the 4 KB capture and against I11; the template
  returns only the two fields `ha_scenes` needs.
- **Poll the scene list on a timer.** Unnecessary and wasteful; scene membership changes rarely, and
  the tool is called only when an agent needs it.
- **A 19th tool.** The existing `ha_scenes` is the right home; adding a tool only to change its result
  would grow the contract.

## Consequences

- I11 is amended: bound-row polling stays per-entity `/api/states`, but `ha_scenes` may use one fixed,
  caller-input-free template on demand. The exception is named here so it is not read as licence for
  polling templates.
- **+4 KB static DRAM** for the scene capture buffer (`HA_SCENE_BODY_MAX`), held in `ha.c`. The image
  and heap budgets are unchanged elsewhere.
- [`../MCP-API.md`](../MCP-API.md), [`../../README.md`](../../README.md),
  [`../threat-models/device.md`](../threat-models/device.md) and [`../AUDIT.md`](../AUDIT.md) describe
  the new behaviour; `ha_scenes`'s 503-vs-empty-list rule is part of the contract.
