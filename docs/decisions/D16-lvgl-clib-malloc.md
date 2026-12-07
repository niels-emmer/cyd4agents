# D16 — LVGL allocates from the ESP-IDF heap, not a fixed 64 KB pool

**Date:** 2026-12-07
**Status:** accepted — replaces LVGL's implicit default allocator

## Context

LVGL 9.6's Kconfig choice for malloc source defaults to `LV_USE_BUILTIN_MALLOC`, and with the default
`LV_MEM_SIZE=65536` the firmware reserved a **64 KB pool in `.bss` at link time**. The rendered UI
(eight rows, a modal, a banner, a status strip) uses only a few KB of it, so most of that fixed pool
was dead DRAM on a 320 KB, no-PSRAM board. On the accepted unit, 0.2.2 idled at **40,132 bytes free
heap / 29,696 bytes largest free block**. This was H1 in the architecture review.

## Decision

Set the LVGL allocator choice in [`firmware/sdkconfig.defaults`](../../firmware/sdkconfig.defaults):

```
CONFIG_LV_USE_CLIB_MALLOC=y
CONFIG_LV_USE_BUILTIN_MALLOC=n
```

LVGL's `malloc`/`realloc`/`free` now go to the ESP-IDF heap (`MALLOC_CAP_8BIT`), and the 64 KB
static pool is gone. No other LVGL setting changes: the same LVGL 9.6.0, fonts, colour depth and draw
buffers.

## Why (measured on the accepted unit, 192.168.101.220)

| Metric | 0.2.2 (built-in pool) | D16 (CLIB) |
|---|---|---|
| `/health` idle heap | 40,132 | **85,324** (88,064 at boot) |
| `/api/device` freeBlock | 29,696 | **59,392** |
| Max 8-row screen, all themes | — | 81–83 KB free / 59–63 KB block |

The change is config-only and strictly adds headroom. The heap-guard floors stay at **12 KB free /
6 KB largest block**: no evidence required re-tuning, and raising them would risk spurious `503`s
without catching a regression that reintroduces the pool (a restored pool still leaves ~40 KB free,
above any sane floor).

## Rejected alternatives

- **Keep the 64 KB pool.** Wastes roughly 59 KB of the board's 320 KB DRAM for a ~5 KB working set.
- **Shrink `LV_MEM_SIZE` to a few KB.** Saves most of the pool but keeps a second allocator with an
  arbitrary ceiling and a second failure mode.
- **`LV_MEM_ADR` pointing at a heap allocation.** More moving parts for the same result.

## Consequences

- LVGL allocations share the heap with the HTTP/MCP transients, so `freeBlock` (not `free`) stays the
  monitored number. Measured largest block at rest is 59 KB and never below 51 KB during repeated
  rebuilds — far above the 6 KB guard floor.
- A failed allocation inside LVGL returns NULL (`LV_USE_ASSERT_MALLOC` is off); the heap guard keeps
  the heavy HTTP paths from getting there.
- The host simulator and unit tests are unaffected: `sim/` builds its own LVGL; only the device
  `sdkconfig` changes.

## Verification

Full device pass after one flash (NVS/SPIFFS preserved): 19 tools and `tools/list`, `help` rows (all
9 row types), `screen_set` + `screen_edit` + `row_update`, slate/paper/contrast (screen model and a
230,415-byte framebuffer PPM each), the `ask` modal answered by a replayed tap, live HA
(`ha_states`/`ha_scenes`), °C units preserved through a poll, and no reboot (uptime monotonic).
