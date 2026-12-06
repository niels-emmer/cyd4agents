# D10 — No on-device screenshots; verify via the model, the simulator and a human

**Date:** 2026-12-06 · **Status:** accepted

## Context

The prior project verified UI changes with `cyd preview`: the device dumped its framebuffer over the
host link and the host turned it into a PNG. That path was a workaround for a remote daemon, and it
carried real costs: staging buffers, a 150 KB transfer, and a tiling bug that produced plausible but
shifted images (it compared flush areas against the emitted chunk count, which lags by up to a
chunk).

This device has no host to send a screenshot to, and every byte of DRAM is budgeted.

## Decision

- **No screenshot capture on the device.** No framebuffer dump route, no PNG encoder, no staging
  buffers.
- Verification is three-layered: **`screen_get`** (the model the device holds), **`device_status`**
  (health, revision, HA state), the **simulator** in CI (the firmware's own `ui/` code rendered on the
  host, pixel-diffed against references), and a **human looking at the panel** for the final visual
  verdict.

## Why

- **The panel is in the room.** For a device whose whole purpose is a local display, the authoritative
  check is a person looking at it; an agent does not need a picture to know it set the right rows.
- **The model is the contract.** `screen_get` returns exactly the title and rows that were accepted,
  which is what an agent can reason about; pixels are the firmware's business.
- **The simulator catches regressions.** It compiles the same `ui/` code, so a layout change that
  breaks rendering fails CI without a board or a capture path.
- **The capture path was a bug source.** The prior tiling bug was invisible to length checks and
  shipped a wrong image; removing the path removes the class of bug.
- **It saves DRAM and flash.** No staging buffers, no encoder, no transfer code.

## Rejected alternatives

- **Framebuffer dump over HTTP.** 150 KB per image, staging buffers the budget cannot spare, and the
  tiling failure mode again.
- **A hardware capture (HDMI/analog).** Does not exist on this board.
- **No visual verification at all.** The simulator is cheap and catches layout drift; dropping it
  would make every UI change unverified until a human looks.

## Consequences

- **An agent cannot literally see the screen.** It can read the model and the health; a human (or the
  simulator) confirms appearance. Docs and tool descriptions must say this plainly.
- **The simulator must stay faithful.** It compiles the firmware's `ui/` and `model/` code; if it
  drifts into a reimplementation, it stops being evidence. CI's reference images are the guard.
- A future PSRAM board could afford a capture path, but it would be a new decision with a real
  consumer, not a reflex.
</content>
