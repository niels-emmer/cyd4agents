# D01 — The device is the server

**Date:** 2026-12-06 · **Status:** accepted

## Context

The prior project, `cyd-macropad`, split into a TypeScript **host daemon** that owned state and a
device that rendered a pushed layout. That split is correct for a macropad: the daemon executes
shell commands and synthesises keystrokes, which the board cannot do, and a macro pad is a desktop
peripheral anyway.

`cyd4agents` has the opposite requirement: an agent in a chat must be able to put a value in a room,
ask a human a question, and control Home Assistant **with no laptop awake and no service running**.
A host daemon would reintroduce exactly the dependency the product exists to remove.

The prior firmware also measured the cost of the host protocol: a WS frame reader (8.2 KB), four WS
send buffers (16.8 KB) and the serial host link (~2 KB) — about **27 KB of static DRAM** that the
device no longer needs if it stops being a renderer for a host.

## Decision

The ESP32 is the **server and the single state owner**. It runs `esp_http_server`, the MCP endpoint,
the REST mirror, the screen model, the prompt, the event ring, the HA poller and the renderer. There
is no runtime process on any other machine. The Node toolchain exists to build, flash and provision
only.

## Why

- **The distance between “the agent decides” and “the pixels change” contains no host.** One HTTP
  request reaches the device; there is no daemon to start, find, authenticate or keep alive.
- **The inversion pays for itself.** Deleting the host-facing protocol frees ~27 KB; the server adds
  ~14 KB static plus ~5 KB of LVGL heap, so it fits where the protocol was (see
  [`ARCHITECTURE.md`](../ARCHITECTURE.md#resource-budget-the-real-constraint)).
- **Offline is a feature, not a fallback.** The device renders its cached screen before WiFi starts,
  so the panel is useful with no agent and no network.
- **One failure domain.** A host + device design has two things to debug; this has one, and its state
  is exactly what `/api/screen` returns.

## Rejected alternatives

- **Keep the host daemon and add an agent-facing API to it.** Reintroduces the laptop/service
  dependency, and the product is then a macropad with a display, not a self-contained surface.
- **A thin host proxy that forwards MCP to the device.** Two processes, two networks, two auth
  domains, and the host still has to be awake; it buys nothing the device cannot do itself.
- **ESPHome.** Builds its UI at compile time; it cannot accept a screen at runtime. Useful only for
  its CYD pin tables.
- **A cloud relay.** Adds accounts, latency and a privacy problem for a device that lives on the
  same LAN as the agent.

## Consequences

- The device is constrained: no shell actions, no plug-ins, no remote code, no arbitrary UI. Changes
  to behaviour need a firmware build and a USB flash (D11).
- The DRAM budget is a first-class design input; every new buffer competes with the frame path.
- Documentation must never imply a host process. A PR that adds a daemon, a shadow model or an
  authoritative host file is an architecture change, not a feature.
- The prior repo stays separate; copied hardware code has no upstream sync (D09).
</content>
