# Audit — integrated v2

Point-in-time security and code audit of the integrated tree: five finished worker branches merged
into `main` plus the glue that connects them (HA-config surface, self-describing tools, `help`,
discovery, async `events/wait`). It follows the ten checks in [`PROCESS.md`](PROCESS.md). This
session was **local only**: no push, no PR. The firmware was built, flashed and exercised on the
accepted board; after the final HA-config guard it was rebuilt and reflashed once so the board runs
the audited image.

Commands run for this audit:

```
npm run fw:test        # 9 binaries, 427 checks, 0 failures
npm run sim:check      # 4 fixtures, 320x240, 0 pixels differ
npm run check:secrets  # clean
npm run check:docs     # clean (32 markdown files)
npm run fw:build       # Docker; image 1,406,656 bytes (0x1576c0), 33 % of 2.0 MB app free
```

## Ten-point checklist

| # | Check | Result | Evidence |
|---|---|---|---|
| 1 | No secrets | **pass** | `npm run check:secrets` clean. Only placeholders (`<ssid>`, `<ha-token>`, `<device-token>`). No tracked `.env`, `sdkconfig` or build binary. The HA token in `~/.config/cyd4agents/ha_token` was never read, copied or used. |
| 2 | Bearer gate | **pass** | `httpd.c` gates every handler including the catch-all. Exactly three public routes: `/health`, `/` (landing) and `/.well-known/mcp.json` (discovery), by [D14](decisions/D14-intentional-public-routes.md). `GET /mcp` is `405`; an unauthenticated unknown path is `401`; the bearer compare is constant-time (`cyd_ct_equal`). |
| 3 | Secrets only in NVS | **pass** | HA URL/token, device token and WiFi credentials live in the `cyd` NVS namespace. `ha_config_set` accepts an HA token but every read path (`ha_config_get`, REST, logs) returns only `hasToken`; a URL change while a token is stored requires the token in the same call, so the stored token cannot be forwarded to a new host. The generated device token is printed once at first boot only. |
| 4 | Bounded JSON | **pass with an accepted deviation** | Body ≤ 4096, screen ≤ 3072, 8 rows, field caps enforced; malformed/oversized input rejected whole (host-tested). Transport uses one checked per-request body (4 KB) and response (16 KB) allocation, freed on every path — accepted by [D13](decisions/D13-bounded-transient-allocations.md), which amends I3. |
| 5 | No full framebuffer | **pass** | `BOARD_LCD_BUF_BYTES = 320×20×2 = 12,800`, `_Static_assert ≤ 15 KB`; no 320×240×2 allocation. PPM capture streams flushed bands. |
| 6 | Async asks | **pass** | `ask`, `wait_for_answer` and `/api/events/wait` clone the request with `httpd_req_async_handler_begin()`, run on a short-lived task and always call `httpd_req_async_handler_complete()`. The HTTP worker is released before the wait. |
| 7 | Per-entity HA | **pass** | `ha.c` polls `GET /api/states/<entity>` per bound row, 5 s, ≤8, never the dump, 2 KB buffer. `ha_call` validates `domain`/`service` (`[a-z0-9_]+`) and `entity_id` (`[a-z0-9_.]+`). `ha_states` returns a fixed attribute subset and can read any named entity directly. After F14, all HA I/O runs on a dedicated 8 KB task (never the HTTP worker) and the body is captured via `HTTP_EVENT_ON_DATA`. |
| 8 | Tests and simulator | **pass** | `npm run fw:test`: 389 checks across 9 binaries. `npm run sim:check`: 4 fixtures at 320×240, 0/76800 pixels differ. CI runs both. |
| 9 | Docs integrity | **pass** | `npm run check:docs`: 32 Markdown files, links/anchors/index clean. |
| 10 | Threat model current | **pass** | `threat-models/device.md` updated for the three public routes, constant-time compare, HA validation, write-only token, async waits and the D13 transport allocation. |

## Findings

| # | Severity | Finding | Status | Evidence / recommendation |
|---|---|---|---|---|
| F1 | Medium | `ha_call` interpolated `domain`/`service`/`entity_id` into the URL/body with only length bounds. | **fixed** | `cyd_ha_valid_name()` / `cyd_ha_valid_entity()` before building the request; host tests in `tests/test_ha.c`. |
| F2 | Low | HTTP/MCP allocated body/response per request; I3 said "never malloc". | **accepted** | Bounded, checked and freed; [D13](decisions/D13-bounded-transient-allocations.md) amends I3. Response raised to 16 KB for the self-describing listing. |
| F3 | Medium | `ask`/`wait_for_answer` held an HTTP worker for ≤25 s; `/api/events/wait` polled on a worker. | **fixed** | Async handler + short-lived task for all three blocking paths; one response per request; completion on every path. |
| F4 | Low | Screen store was a single file, no read-back or second slot. | **fixed** | Two slots (`/spiffs/screen.0/.1`), inactive-slot write, byte-for-byte read-back, NVS pointer commit, legacy migration; `tests/test_store.c`. |
| F5 | Low | Bearer compare was `strcmp`. | **fixed** | Constant-time `cyd_ct_equal` (volatile fold), host-tested in `tests/test_httpd_helpers.c`. |
| F6 | Low | `GET /` was a public health alias and `/*` returned an unauthenticated `404`. | **superseded** | `/` is now a static landing page, discovery is `/.well-known/mcp.json`, the catch-all is gated (unauth `401`). [D14](decisions/D14-intentional-public-routes.md). |
| F7 | Low | `set_brightness` applied but did not persist. | **fixed** | Persisted in NVS on both the REST and MCP paths; restored after display init. |
| F8 | Low | No simulator or automated visual gate. | **fixed** | `sim/` renders the firmware's own UI with LVGL 9.6; `sim:check` diffs 4 fixtures; CI job added. References regenerated for the hidden title bar. |
| F9 | Info | Dead static `patch_value()`; missing `<stdlib.h>`. | **fixed** | Helper removed in the store branch; `<stdlib.h>` was added in the prior consolidation; host build no longer needs `-Wno-unused-function`. |
| F10 | Info | `ha_states` returned only `state` for bound rows; `attr` unused. | **fixed / narrowed** | Returns `{entity,state,attrs}` with a fixed five-key subset and reads any named entity directly. `status.attr` remains reserved. |
| F11 | Info | Event ring is RAM-only. | **accepted / deferred** | By design (D05); documented. No durable history. |
| F12 | Info | Home Assistant is unconfigured on the accepted unit. | **closed / exercised** | HA was configured on the accepted unit and the M5 checks were run (see the F14 follow-up). The first real call exposed F14, now fixed and re-verified. |
| F13 | Medium | `ha_config_set` originally allowed changing the HA `url` without a token, which would have sent the stored long-lived token to the new host on the next poll — an exfiltration path for an agent holding only the device token. | **fixed during integration** | A URL change while a token is stored now requires the token in the same call (`400 "token is required when changing the url"`). Discovery/docs state the rule. No read path returns the token. |
| F14 | High | With HA configured, the first `/api/ha/states` call panicked the device: `LoadProhibited`, `EXCVADDR 0x00b83fc4`, corrupted backtrace, reboot. The HA HTTP client ran on the 6144-byte `esp_http_server` worker; `cyd_ha_states_json` reserved a ~3.8 KB `cyd_screen_t` frame and `esp_http_client` added its own stack on top, overflowing into heap and corrupting a ready-list owner pointer, so the next context switch died in `prvSelectHighestPriorityTaskSMP`. | **fixed** | All HA HTTP I/O now runs on a dedicated 8 KB `ha_http` task; the states snapshot is heap-allocated; the response body is captured via `HTTP_EVENT_ON_DATA` (perform discards it); `null` attributes are treated as absent; every failure returns a structured `503` and no reboot. Host tests: `tests/test_ha.c` (URL/header build, parsing, refused/timeout/non-2xx/empty/malformed/no-mem). Re-verified on the accepted unit: sensor value returned, `light.desk_light` toggled off→on→off, no reboot. |

## Re-run of the device checks

| Check | Result |
|---|---|
| `npm run fw:build` | image 1,407,280 bytes (0x157930), 33 % of the 2.0 MB app partition free |
| Flash (`scripts/fw-flash.sh /dev/cu.usbserial-2014310`) | wrote + verified 1,407,280 bytes at 0x10000; hard reset OK |
| `curl http://192.168.101.220/health` | `{"fw":"0.1.0","ip":"192.168.101.220","heap":79036,"wifi":true,"uptime":10}` |
| `curl http://192.168.101.220/.well-known/mcp.json` | `{"name":"cyd4agents","mcp":"/mcp","protocol":"2025-06-18","auth":"bearer","health":"/health","tools":18}` |
| `curl http://192.168.101.220/` | static landing page (HTML) |
| MCP `initialize` / `tools/list` / `ha_config_get` | **pass** (at integration time; HA is configured now — see the F14 follow-up). `initialize` echoes `2025-06-18` as `cyd4agents`; `tools/list` returns **18 tools**, including `ha_config_get`, `ha_config_set` and `help`; at that time `ha_config_get` reported `configured:false`, `hasToken:false`. The token was read from the 0600 file into a shell variable, used only in the Authorization header, and never printed. `tests/test_mcp.c` also asserts the same shape on the host. |
| HA configure | **not done**, by instruction. The orchestrator will configure HA with the real token. |

## Follow-up — first real HA call (F14), 2026-12-06, local only

Once HA was configured on the accepted unit (`http://192.168.101.252:8123`, plain HTTP on the LAN),
the first `GET /api/ha/states?entity=sensor.niels_phone_battery_level` crashed the device. Reproduced
under serial capture, the orchestrator's `serial-capture.mjs` running while curling:

```
Guru Meditation Error: Core 1 panic'ed (LoadProhibited).
PC 0x4008cda8  A8 0x00b83f80  EXCVADDR 0x00b83fc4  EXCCAUSE 0x1c
Backtrace: 0x4008cda5 0x4008c584 0x4008c536 |<-CORRUPTED
Rebooting...
```

Root cause, confirmed by symbolising the flashed ELF (`ELF SHA256 c058d991`): the panic PC is inside
FreeRTOS `prvSelectHighestPriorityTaskSMP` walking the ready-task list; `A8` (a `TCB*` taken from a
list item's `pvOwner`) is the garbage `0x00b83f80`, and the fault at `+0x44` is `0x00b83fc4`. The HA
request had overflowed the 6144-byte HTTP worker stack and corrupted that owner pointer. Static frame
accounting from the ELF showed the chain `ha_states_get_gated` (256) → `run_tool` (208) →
`cyd_api_call` (288) → `cyd_ha_states_json` (**3792** — the `cyd_screen_t` local) → `append_state_entry`
(192) → `cyd_ha_get_state_full` (176) → `request` (736) plus the `esp_http_client`/lwip frames: far
past 6144 before the client even connected. This was missed because HA was unconfigured during the
integration audit (F12), so the HTTP path had never run.

Two further latent bugs surfaced while verifying the fix, both now fixed:

1. **Body never captured.** `esp_http_client_perform()` reads and discards the body (it expects an
   application event handler), so `esp_http_client_read_response()` after perform always returned 0
   and every read failed to parse. The body is now captured through `HTTP_EVENT_ON_DATA` into a
   bounded buffer.
2. **Null attributes failed the parse.** An off light reports `"brightness": null` (and other null
   colour attributes); the parser treated a null numeric/string attribute as a hard failure, so
   `light.desk_light` returned `503` while off. `null` is now treated as absent.

Fix: all HA HTTP I/O runs on a dedicated 8 KB `ha_http` task (`firmware/main/net/ha.c`), so no caller
task carries the `esp_http_client` stack; the states entity snapshot is heap-allocated instead of
reserved on the stack; requests use a 4 s timeout; every outcome (refused, timeout, non-2xx, empty
body, malformed JSON, missing fields, `null` attributes) returns a structured error, and
`/api/ha/states` now returns `503` (with `ha:false`) rather than an empty array when a direct read
fails. The `ha_states {entity?}`, `ha_call`, `ha_scenes` and `ha_config_get/set` contracts are
unchanged.

Verification on the accepted unit (final image flashed once for delivery):

| Check | Result |
|---|---|
| Build | `npm run fw:build`: image **1,406,656 bytes (0x1576c0)**, 33 % of the 2.0 MB app free |
| Host tests | `npm run fw:test`: **9 binaries, 427 checks, 0 failures** (`test_ha` grew from 70 to 131) |
| `GET /api/ha/states?entity=sensor.niels_phone_battery_level` | `200`, `state:"66"`/`"67"` with `friendly_name`/`unit_of_measurement`; two calls, uptime 21→21→29 s, no reboot |
| Serial during the calls | no `Guru`, no `Rebooting`; uptime climbed continuously to 67 s |
| `GET /api/ha/config` | `{"url":"http://192.168.101.252:8123","configured":true,"hasToken":true}` |
| `GET /api/device` | `ha:true` (device reaches HA) |
| `GET /api/scenes` | `200`, `[]` (no scene rows bound) |
| `ha_call` reversible toggle | `light.desk_light` off → **on** → **off** (verified after each step; authoritative HA state `off` after) |
| Device → HA reachability | **reachable** (the LAN does not isolate the device from HA) |

No token was printed: the device token was read from the 0600 file into a shell variable and used
only in the `Authorization` header; the HA token was used the same way for direct verification
reads. The light was left in its original `off` state.

## What this integration changed

- Merged `ao/atomic-store`, `ao/ha-endpoints`, `ao/title-bar`, `ao/httpd-fixes` and `ao/visual-sim`
  into an integration branch from `a4f5f28` with `--no-ff`, then fast-forwarded `main`.
- Resolved `scripts/fw-test.sh` as a **union**: store, HA, fixture and HTTP-helper suites all run.
- Wired `ha_config_get`/`ha_config_set` through `api.c`, `httpd.c` (`GET`/`POST /api/ha/config`) and
  `mcp.c`, without exposing the token.
- Rebuilt `tools/list` as 18 self-describing tools (full screen schema and `ask.options`), added
  `help`, and raised `RESP_MAX` to 16 KB deliberately (D13).
- Added the public landing page and `/.well-known/mcp.json`; gated the catch-all (D14).
- Applied the async pattern to `POST /api/events/wait`.
- Fixed the simulator's duplicate `cyd_ui_sync` symbol and regenerated its references for the
  default-hidden title bar.
- Closed the HA-config token-forwarding path described in F13.
- Reconciled README (full Agent API reference + client configs), ARCHITECTURE, DEBUGGING, DECISIONS,
  DEVELOPMENT, INVARIANTS, MCP-API, PLAN, PROCESS, SECURITY, THIRD_PARTY and the threat model.

## Remaining findings

Only F11 (RAM-only event ring, by design) remains. F12 (HA credentials not provisioned) is now
closed: HA was configured on the accepted unit and the M5 checks were run, which surfaced and fixed
F14. Nothing in the repository contains either credential. (F12 remains accurate as a statement
about the repository; the credentials live only in NVS and the 0600 config files.)
