# Changelog

All notable changes to this project are documented in this file.

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and this project
follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

## [Unreleased]

## [0.1.0]

First release: the v1 device, implemented and hardware-accepted.

### Added

- **Row screen model.** A screen is a title and up to eight typed rows (`status`, `action`, `toggle`,
  `stepper`, `divider`); the firmware owns every rectangle, and an agent sends geometry-free values
  only. `row_update` patches a single row in place so a polled sensor does not flicker.
- **Three theme presets.** `slate` (default), `paper` and `contrast`, selected per screen with
  `theme` and persisted with it.
- **MCP server and REST mirror.** JSON-RPC 2.0 over stateless `POST /mcp` (protocol `2025-06-18`)
  with **18 self-describing tools**, each with a description and input schema, plus a thin REST
  mirror under `/api/*`. One bearer gate protects everything except the three designed public
  routes (`/health`, `/`, `/.well-known/mcp.json`).
- **Interaction.** `ask` modals answered by touch, blocking waits that run off the HTTP worker,
  alerts as a banner, and a 16-entry event ring with monotonic sequence numbers and presence.
- **Home Assistant.** Per-entity state polling with recovery and backoff, validated service calls,
  scene listing through one fixed template request, and HA configured at runtime without a reflash.
- **Persistence.** A two-slot SPIFFS screen cache with an NVS slot pointer (torn writes keep the
  previous screen), plus WiFi credentials, the HA token, the device API token and backlight level in
  NVS. The cached screen renders on boot before the network starts.
- **Serial provisioning.** `CYDWIFI`, `CYDHA` and `CYDTOKEN` lines on the 115200 console, with a
  generated device API token on first boot when none is set.
- **Host simulator.** A device-free LVGL renderer that compiles the firmware's own model and UI and
  pixel-diffs every fixture against committed references (`npm run sim` / `npm run sim:check`); the
  README screenshots are simulator renders.
- **Verification gates.** Host tests for the pure modules, a docs link/anchor/decision-index check, a
  secret scan, and a firmware build kept separate and run on demand.

### Notes

- **No OTA.** Updates are USB-only; the 4 MB flash is partitioned as a 2.0 MB app plus ~1.94 MB
  SPIFFS, with no `ota_*` slots and no network update path.
- Plain HTTP is a deliberate LAN-only decision (no PSRAM for TLS). Do not expose the device to the
  internet.
