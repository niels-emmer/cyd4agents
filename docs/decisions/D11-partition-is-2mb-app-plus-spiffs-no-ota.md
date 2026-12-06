# D11 — Re-partition to 2.0 MB app + ~1.94 MB SPIFFS, no OTA

**Date:** 2026-12-06 · **Status:** accepted

## Context

The board has 4 MB of flash. The prior project used a 1.5 MB factory app and ~2.3 MB SPIFFS for an
asset cache, and measured 1.33 MB of the 1.5 MB app in use with WiFi, WebSocket, LVGL and the store.
This project deletes the WebSocket protocol but adds `esp_http_server`, a JSON parser, an
`esp_http_client` HA path and the MCP dispatcher. The screen cache is at most a few kilobytes, not
gigabytes of icons.

OTA was never part of the plan: updates are USB-only (I12).

## Decision

`partitions.csv`:

| Partition | Size | Purpose |
|---|---|---|
| `factory` (app) | **2.0 MB** | firmware image |
| `storage` (SPIFFS) | **~1.94 MB** | screen cache (single-slot in v1), calibration backup |
| (no `ota_0` / `ota_1`) | — | no OTA |

Flash offsets: bootloader `0x0`, partition table `0x8000`, app `0x10000`.

## Why

- **The app needs the room.** The server code is larger than the protocol it replaces even though the
  protocol was larger in DRAM; 2.0 MB leaves headroom for IDF + LVGL + the HTTP client without
  cutting features on every build.
- **The cache needs almost nothing.** A screen record is ~2 KB; two slots plus SPIFFS overhead is
  trivial. Giving the rest of the flash to an unused asset cache would be waste.
- **OTA is the wrong trade on this device.** Dual app slots plus rollback would consume the flash and
  add a bootloader/partition/rollback surface, for a desk device whose update path is a USB cable in
  the same room. It also adds a remote update path to attack.
- **The measured baseline supports it.** The prior image used 1.33 MB of 1.5 MB; 2.0 MB keeps the
  same features plus the server, and the build measures the image every time.

## Rejected alternatives

- **Keep 1.5 MB app / 2.3 MB SPIFFS.** Too tight for the server; the fallback would be cutting rows
  or HA features to fit flash, which is the wrong constraint to optimize.
- **OTA with two app partitions (~2 MB each).** Consumes nearly all flash, needs rollback and a
  network update path; contradicts I12 and the threat model.
- **All flash to SPIFFS.** No room for the app.
- **A single 4 MB app partition.** ESP-IDF expects the app at the start; a 4 MB app leaves no storage
  and no partition table headroom, and the image does not need it.

## Consequences

- **Updates are USB-only.** A bricked device needs a cable; there is no remote recovery. That is
  accepted for this product.
- **Flashing must use the new offsets.** An app flashed at the old offset boots the old image or not
  at all; [`DEVELOPMENT.md`](../DEVELOPMENT.md#flash) records them.
- The storage partition is mostly empty. That is intentional; it is not an invitation to add an asset
  pipeline without a new decision.
- If the image ever approaches 2.0 MB, the answer is to remove code (or move to a PSRAM board), not to
  steal the storage partition.
</content>
