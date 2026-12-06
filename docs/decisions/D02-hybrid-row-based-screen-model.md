# D02 — Hybrid row-based screen model

**Date:** 2026-12-06 · **Status:** accepted

## Context

An agent needs to express a useful 320×240 screen without knowing anything about layout, and the
device needs to render it with ~2 KB of model state and no full framebuffer. Three shapes were
considered: a grid of tiles (the macropad model), a free-form canvas of coordinates and pixels, and
a document of semantic rows.

The screen has to carry live Home Assistant values and controls, not just labels: a temperature that
updates, a light that toggles, a setpoint that steps.

## Decision

A screen is a **title plus up to 8 typed rows**: `status`, `action`, `toggle`, `stepper`, `divider`.
The document carries values, labels, tones and entity bindings — never pixels, colours, coordinates
or images. The firmware owns every rectangle and all presentation. `screen_set` replaces the screen;
`row_update` patches one row in place.

## Why

- **The model is tiny and fixed.** Eight rows of fixed arrays is ~2 KB; there is no layout tree, no
  style engine and no document history to store.
- **Rows match the job.** A status row *is* a sensor, a toggle *is* a light, a stepper *is* a
  setpoint, an action *is* a scene. The agent expresses intent, not geometry.
- **Bounded parsing is possible.** Every field has a length and an enum; unknown fields are rejected
  with a `400` naming the field (I3). A free-form document cannot promise that.
- **`row_update` avoids flicker.** The HA poller patches one value in place; a rebuild every 5 s
  would flash the whole panel.
- **It keeps the agent honest.** There is no way to ship an unreadable 6 px font or an overlapping
  button; the worst case is a bad label, not a broken screen.

## Rejected alternatives

- **A grid of tiles (the macropad model).** Needs geometry, themes, icons and a cell model; it
  answers “where is the button”, which is the wrong question for a status panel, and it costs more
  state than the server can spare.
- **A free-form canvas (x/y/w/h, colours, images).** 320×240 RGB565 is 150 KB — there is no
  framebuffer to draw into (I1) — and an agent can trivially produce an unreadable or overlapping
  layout. It also invites a styling language the device cannot afford.
- **HTML-ish markup with a mini renderer.** A parser plus a layout engine plus fonts; more code than
  the rest of the server, for less control.
- **A single scrolling text log.** Cheap, but it cannot express a toggle, a stepper or a tap target,
  which are the point.

## Consequences

- v1 is **text and controls only**; icons are deferred (a PSRAM board would be needed to hold enough
  bitmaps).
- Adding a row type is a firmware change plus a contract change in
  [`MCP-API.md`](../MCP-API.md#rows), not a client-side extension.
- Eight rows is a hard limit. The documented fallback under DRAM pressure is six (see the budget in
  [`ARCHITECTURE.md`](../ARCHITECTURE.md#resource-budget-the-real-constraint)).
- Layout quality is the firmware's responsibility; the agent cannot fix a bad row by styling it.
</content>
