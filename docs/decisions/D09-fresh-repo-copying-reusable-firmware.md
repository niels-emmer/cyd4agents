# D09 — Fresh repo, copying reusable firmware; Node tooling is build-time only

**Date:** 2026-12-06 · **Status:** accepted

## Context

The hardware path (ILI9341 partial draws, XPT2046, LVGL port, SPIFFS/NVS plumbing, CH340 flashing)
is proven in `cyd-macropad`. The application architecture is not reusable: that project is a host
daemon plus a renderer, and this one is the inverse (D01). The prior repo also carries a WebSocket
protocol, screenshots, themes, icons, profiles and a TypeScript runtime that this product deletes.

Two questions: fork and strip, or start fresh and copy; and what role does Node play?

## Decision

- **New repository**, independent history and docs.
- **Copy** the reusable hardware modules (`display/`, `touch/`, the LVGL port setup, SPIFFS/NVS
  helpers) and adapt them; write the server, model, events and HA client new.
- **Node is build/flash/provision only.** `package.json` holds scripts and dev tooling; it has **no
  runtime `dependencies`** and nothing from it ships to the device (D01).
- Keep the prior repo as-is; no attempt to keep the two firmware trees in sync.

## Why

- **The architectures are incompatible.** Forking would leave a dead host protocol, a screenshot
  path and a theme system in the tree, and every future reader would have to be told which half is
  live. Deleting them is cheaper than explaining them.
- **The hardware code is the expensive part to rediscover.** The two-bus wiring, the inert MADCTL,
  the RGB order and the CH340 control lines each cost hours; copying them preserves those findings.
- **Fresh docs can be true.** The prior `ARCHITECTURE.md` describes a daemon; reusing it would mean
  rewriting every section anyway, with the risk of stale statements surviving.
- **Build-time Node keeps the product self-contained.** The moment a script is needed at runtime,
  the device is no longer the server.

## Rejected alternatives

- **Fork `cyd-macropad` and delete the host half.** Faster to start, but the history, docs, tests and
  CI all describe a product that no longer exists; the clean-up is larger than the copy.
- **A monorepo containing both the daemon and the device server.** Implies a runtime host and blurs
  the one architectural property that matters (D01).
- **Start from an ESPHome CYD example.** ESPHome builds its UI at compile time; it cannot accept a
  screen at runtime (D02), and it hides the panel quirks we need to control.
- **Ship a Node CLI as part of the product.** Would make the laptop a dependency again.

## Consequences

- The copied hardware modules have **no upstream sync**. A fix in the prior repo does not arrive
  here; that is deliberate, and the two trees diverge.
- License compatibility is fine: both repos are MIT.
- The `package.json`, when it exists, is a scripts manifest. A runtime dependency is an architecture
  change requiring a superseding decision.
- Any reusable idea (the two-slot store, the heartbeat format) is re-derived here against this
  architecture, not imported as a protocol.
</content>
