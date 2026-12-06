# Plan

Milestone order for v1. Design lives in [`ARCHITECTURE.md`](ARCHITECTURE.md), rules in
[`INVARIANTS.md`](INVARIANTS.md), rationale in [`DECISIONS.md`](DECISIONS.md), the wire contract in
[`MCP-API.md`](MCP-API.md), commands in [`DEVELOPMENT.md`](DEVELOPMENT.md).

Every milestone ends on a check an agent can run itself. A milestone is not done because the code
compiles; it is done when its check passes on the real device where the check requires one.

**Repository state (v1):** firmware + docs + host tests exist and the firmware is accepted on
hardware (board live at `http://192.168.101.220`, `/health` returns live heap). M0–M5 are essentially
delivered. Known gaps are called out per milestone and collected under [Known gaps](#known-gaps):
**Home Assistant is unconfigured** on the accepted unit, there is **no simulator**, the screen store
is **single-slot**, and blocking `ask` holds an HTTP worker rather than using the async API. Do not
read a target as already true.

## M0 — repo, toolchain, scaffolding

Fresh ESP-IDF project with the reusable modules copied from `cyd-macropad` (display, touch, LVGL
port, SPIFFS/NVS plumbing); `partitions.csv` (2.0 MB app / ~1.94 MB SPIFFS); Node dev scripts
(`fw:build` in pinned `espressif/idf:release-v6.2`, `fw:flash` via host `esptool`, `fw:test`); CI:
build, host tests, docs link check, secret check.

**Done when:** `npm run fw:build` emits `cyd4agents.bin`; `npm run fw:test` is green; CI is green;
the secret scan finds nothing.

**Status: delivered.** `fw:build`, `fw:flash`, `fw:test`, `check:secrets`, `check:docs` and CI's fast jobs exist; the firmware builds and flashes. The firmware-build job is the separate Docker/network job. **No simulator**, so the visual-gate half of M0/M6 is still absent.

## M1 — on-device server bring-up

Port display/touch/UI. WiFi credentials from NVS with serial provisioning (`CYDWIFI`).
`esp_http_server` on :80 with a public `/health` (`{fw, ip, heap, wifi, uptime}`), the
bearer gate around everything else, and a five-second heartbeat logging `heap=`, `free_block=`.
**No `/ws`.**

**Done when:** the device joins WiFi and `curl http://<ip>/health` returns JSON with live heap;
re-provisioning works; a boot with no WiFi still renders the default screen; a request without the
token gets `401` on every non-`/health` route.

**Status: delivered.** `/health` returns live heap; serial provisioning stores `CYDWIFI`/`CYDHA`/`CYDTOKEN`; no-WiFi boot renders the welcome screen; every gated route returns `401` without the token. `GET /` also returns the health body (a public alias) — see Known gaps.

## M2 — screen model + renderer

`cyd_screen_t`, in-place bounded JSON parse for `screen_set`, JSON writer for `screen_get`, two-slot
SPIFFS persistence with an NVS pointer, the LVGL renderer for all five row types, the compiled-in
default boot screen, and REST `/api/screen` + `/api/screen/row/{id}`.

**Done when:** posting a 5-row screen makes the panel match; `row_update` changes one value with no
flicker; a reboot restores the screen; the simulator diff is within tolerance; malformed/oversized
documents return `400` and change nothing.

**Status: delivered, with a store gap.** All five row types render, `row_update` patches in place, `screen_set` bumps `rev`, and `/api/screen` + `/api/screen/row/{id}` work. **The store is single-slot**, not two-slot + NVS pointer, so a torn write can lose the cache (I6 gap). The simulator diff in the done-when line did not happen (no simulator).

## M3 — MCP layer

`POST /mcp`: `initialize`, static `tools/list`, `tools/call` dispatch and the bearer gate, with
`GET /mcp` → `405`. Verify with a real client (`npx -y mcp-remote http://<ip>/mcp` or a scripted
JSON-RPC test).

**Done when:** an MCP client lists 15 tools and runs `screen_set` then `screen_get` over WiFi; a
missing token is `401`; an unknown method is `-32601`.

**Status: delivered.** An MCP client lists 15 tools, `screen_set`/`screen_get` work over WiFi, an unknown method is `-32601`, and a missing token is `401`.

## M4 — events, prompts, alerts (the interaction heart)

Event ring and `events_get`; `alert`/`dismiss` with banner; `ask`/`wait_for_answer`/`cancel_prompt`
via `httpd_req_async_handler_begin()`; `presence`; `user_call`; LED and 30 s escalation.

**Done when:** an agent calls `ask`, the human taps, and the answer returns in the same call; a
timeout leaves the prompt and `wait_for_answer` continues; `alert` shows and dismisses; concurrent
requests do not deadlock; ring overflow is counted; a second `ask` replaces the first with an event.

**Status: delivered, with an async gap.** Ring/`events_get`, alerts/banner, `ask`/`wait_for_answer`/`cancel_prompt`, presence, `user_call` and LED escalation work on hardware. **`ask` does not use `httpd_req_async_handler_begin()`**; it holds one HTTP worker for ≤25 s (I10 gap). Ring overflow is host-tested and `dropped` is returned by `events_get`.

## M5 — Home Assistant

`esp_http_client` with the token from NVS; `ha_states`/`ha_call`/`ha_scenes`; the bound-row poller
(per-entity `/api/states/<entity>`, 5 s, ≤8 entities); `toggle`/`stepper` execute services.

**Done when:** a bound sensor updates on the panel with no agent; tapping a toggle changes a real
light; a scene button works; HA down shows `—` and recovers; a TLS-only HA is documented as a blocker,
not worked around.

**Status: client delivered; HA unconfigured on the accepted unit.** `esp_http_client`, `ha_states`/`ha_call`/`ha_scenes`, the 5 s ≤8-entity poller and toggle/stepper service calls are implemented, but **no `CYDHA` line has been stored**, so testing a real light change has not been run here. `domain`/`service` are length-bounded, not charset-validated. `ha_states` returns `state` only (no attrs).


## M6 — hardware polish, persistence, docs

Backlight brightness persisted; RGB status (green idle / amber prompt / red error / blue agent call);
WiFi reconnect UI; offline behaviour; heap guard and watchdog policy; the simulator in CI; docs
brought up to date against the built behaviour; secret check green.

**Done when:** the full acceptance matrix passes on device and CI is green.

**Status: partial.** Brightness, RGB status, WiFi backoff, offline render and the two `/debug` endpoints exist. **Brightness is not persisted** across reboot; **the simulator is not implemented**, so CI's visual gate is missing. Docs are reconciled to the built behaviour; the secret scan and docs check are green.

## M7 — agent ergonomics

An `AGENTS.md` snippet for client repos; client config samples (Claude Desktop/Code, OpenCode,
Cursor, `mcp-remote`); the optional dev CLI; a default-experience write-up; the security note.

**Done when:** an agent given only `http://<ip>/mcp` and the token can show a screen, ask a question,
and control an HA light without reading this repository.

**Status: partial.** `AGENTS.md`, `README.md`, `mcp-remote` client guidance and the MCP/REST contract exist. No dev CLI and no full client-config sample set yet.

## Acceptance matrix (run at M6)

| # | Check | Needs |
|---|---|---|
| 1 | `GET /health` returns live heap; no token needed | device |
| 2 | Every other route returns `401` without a token | device |
| 3 | `screen_set` of 5 rows matches the panel; reboot restores it | device + human |
| 4 | `row_update` changes one value without flicker | device + human |
| 5 | MCP client lists 15 tools and calls `screen_get` | device |
| 6 | `ask` returns the tap in the same call | device + human |
| 7 | `ask` timeout leaves the prompt; `wait_for_answer` answers | device + human |
| 8 | `alert` appears and dismisses; sticky needs `dismiss` | device + human |
| 9 | Bound sensor updates with no agent | device + HA |
| 10 | Toggle and scene change real HA state | device + HA |
| 11 | HA down renders `—` and recovers | device + HA |
| 12 | Boot with no WiFi renders the cached screen | device |
| 13 | Ring overflow is counted and ordered | host test + device |
| 14 | `sim:check` passes in CI | host |

## Known gaps

Recorded so the delivered milestones are not overclaimed. Each is a defect/follow-up, not a hidden
caveat; the audit in [`AUDIT.md`](AUDIT.md) cross-references them.

| # | Gap | Plan target |
|---|---|---|
| G1 | Screen store is **single-slot** `/spiffs/screen.json`; no read-back, no NVS slot pointer | two-slot atomic store (I6) |
| G2 | HTTP/MCP use bounded per-request `malloc` for body/response | static fixed buffers (I3) |
| G3 | `ask` blocks one HTTP worker; no `httpd_req_async_handler_begin()` | async handler (I10) |
| G4 | `ha_call` `domain`/`service`/`entity_id` not charset-validated | validated before URL/body |
| G5 | `set_brightness` is applied but not persisted | persisted in NVS |
| G6 | `GET /` is public (health body) and unknown paths return unauth `404` | `/health` the only public route |
| G7 | Bearer compare is `strcmp` (non-constant-time) | constant-time compare |
| G8 | No simulator; no automated visual gate | `sim:check` in CI |
| G9 | Event ring is RAM-only | durable history (deferred anyway) |
| G10 | HA `attrs`/`attr` unused; `ha_states` only returns bound entities | attributes/any-entity read |
| G11 | HA unconfigured on the accepted unit (no URL/token stored) | M5 hardware check |

## Risks

| Risk | Mitigation |
|---|---|
| **DRAM too tight** (no PSRAM) | Delete the host protocol (~27 KB freed); fixed static buffers; 8 rows max; measure boot `heap`/`free_block`; heap guard; fall back to 6 rows or the S3 variant. |
| **HTTPS to HA won't fit** | Require plain HTTP on the LAN (`curl -i http://<ha>:8123/api/` → `401`). If HA is TLS-only internally, stop and revisit (D04), do not bolt on TLS. |
| **MCP client rejects a plain-HTTP remote** | Document `npx -y mcp-remote http://<ip>/mcp` as the per-client bridge; it runs on the agent side, not in the product. |
| **Blocking `ask` stalls the server** | `httpd_req_async_handler_begin`; one pending prompt; 25 s cap; `wait_for_answer` fallback. |
| **JSON parsing bugs** | In-place cursor with strict bounds, no malloc; host tests exercise malformed, oversized and unknown-field input. |
| **Flash overflow** | Re-partition to 2.0 MB app; delete protocol code; `-Os`; measure the image every build. |
| **HA payload size** | Per-entity `/api/states/<entity>` only; never the full `/api/states` dump. |
| **Watchdog reset during long work** | HA on its own task with bounded timeouts; never block the LVGL task; stagger the first poll after WiFi. |
| **Resistive touch accuracy drifts per board** | NVS calibration; log `down raw=… -> (x,y)`; never copy another board's ranges. |
| **An agent leaves a prompt unanswered** | Modal auto-cancels at 5 min; `device_status.pendingPrompt` is visible; LED escalation at 30 s. |
| **Secret leaks into a screen or log** | Parser has no credential field; CI secret scan; tokens read from NVS at use time (I9). |

## Out of scope / deferred

OTA updates; TLS server; mDNS (v1); on-device PNG screenshots; audio/speaker; free-text input;
multi-agent sessions/screens; widget plug-ins; swipe/double-tap gestures; persistent (reboot-surviving)
event history; an always-on subscriber implementation (the design allows one later); icons (text-only
rows in v1 — revisit on a PSRAM board).

## Open items to resolve before or at M5

1. **HA base URL + confirm plain HTTP works** (`curl -i http://<ha-host>:8123/api/` → `401`). Without
   this, M5 is blocked.
2. **HA long-lived token** — provisioned over serial, never committed.
3. **Always-on subscriber?** If urgent alerts/`user_call` should wake an agent out of turn, name the
   host it runs on. Otherwise interaction stays in-turn, which is fully functional via `ask`.
4. **Contract questions** — the `rev` ownership, replaced-`ask` shape, `events/wait` timeout, alert
   tones and modal limits were decided during implementation; see
   [`MCP-API.md`](MCP-API.md#resolved-contract-questions-as-implemented). The remaining deviations
   are listed at [`MCP-API.md`](MCP-API.md#known-implementation-deviations).
</content>
