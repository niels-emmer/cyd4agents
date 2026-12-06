# Audit — consolidated v1

Point-in-time security and code audit of the consolidated tree (both branches merged, docs reconciled,
host tests and CI added). It follows the ten checks in [`PROCESS.md`](PROCESS.md). The rule for this
consolidation was: **fix docs/tests/CI directly; report firmware/security issues without changing
device behaviour.**

Commands run for this audit:

```
npm run fw:test        # 4 binaries, 196 checks, 0 failures
npm run check:secrets  # clean
npm run check:docs     # clean
```

## Ten-point checklist

| # | Check | Result | Evidence |
|---|---|---|---|
| 1 | No secrets | **pass** | `npm run check:secrets`; only placeholders (`<ssid>`, `<ha-token>`, `<device-token>`) in docs. No tracked `.env` or `firmware/sdkconfig`. |
| 2 | Bearer gate | **pass with notes** | `httpd.c` wraps every `/api/*`, `/mcp` POST and `/debug/*` route in the `GATED` macro; `GET /mcp` is `405`. Notes: `GET /` returns the health body publicly, and `/*` returns an unauthenticated `404`. |
| 3 | Secrets only in NVS | **pass** | HA URL/token, device token and WiFi credentials live in the `cyd` NVS namespace. The generated device token is printed **once** on the serial console at first boot (needed for onboarding; physical access already implies root). No token is written to SPIFFS, a screen document, an event or a REST body. |
| 4 | Bounded JSON | **pass with a deviation** | Body ≤ 4096, screen ≤ 3072, 8 rows, field caps enforced; malformed/oversized input rejected whole (host-tested). **Deviation:** the HTTP/MCP layer uses bounded per-request `malloc`, not one static buffer (F2). |
| 5 | No full framebuffer | **pass** | `BOARD_LCD_BUF_BYTES = 320×20×2 = 12,800`, `_Static_assert ≤ 15 KB`; no 320×240×2 allocation. PPM capture streams flushed bands. |
| 6 | Async asks | **deviation** | `ask`/`wait_for_answer` park on a semaphore but hold one `esp_http_server` worker; they do not use `httpd_req_async_handler_begin()` (F3). Other workers keep serving. |
| 7 | Per-entity HA | **pass with notes** | `ha.c` polls `GET /api/states/<entity>` per bound row, 5 s, ≤8, never the dump, 2 KB buffer. Notes: only the `state` string is used; `ha_call` service args are not charset-validated (F1). |
| 8 | Tests and simulator | **pass on tests; simulator absent** | `npm run fw:test` exercises JSON, model, event ring and args. There is no simulator (F8). |
| 9 | Docs integrity | **pass** | `npm run check:docs` (local links + anchors + decision index). |
| 10 | Threat model current | **pass** | `threat-models/device.md` updated for the `strcmp` compare, the public `/` alias, the HA validation gap and the async gap. |

## Findings

Firmware/security findings are **reported, not fixed** here, except where explicitly marked. The
README/PLAN/MCP-API record the user-visible ones, so docs and code agree.

| # | Severity | Finding | Impact | Recommendation |
|---|---|---|---|---|
| F1 | Medium | `ha_call` takes `domain`/`service`/`entity_id` from the request and interpolates them into `/api/services/<domain>/<service>` and the JSON body with only length bounds (`api.c`, `ha.c`). | An agent (semi-trusted) can inject `/`, `?`, `"` etc. Worst case is a request-path shape or body the agent did not intend, against the HA token's scope. | Validate `domain`/`service` against `[a-z0-9_]+` and `entity_id` against HA's entity charset before building the URL/body. |
| F2 | Low | HTTP/MCP allocate the request body and response with `malloc` per request (`httpd.c`, `mcp.c`, `api.c`). | Bounded, but adds fragmentation and a small DoS surface, and contradicts I3's "static buffer" wording. | Move to fixed static buffers, or amend I3 with a decision that bounded transient allocations are acceptable. |
| F3 | Medium | `ask`/`wait_for_answer` block one HTTP worker for ≤25 s instead of `httpd_req_async_handler_begin()` (`httpd.c`/`api.c`). | Concurrent `ask`s can exhaust the worker pool; health/status still answer on other workers. Contradicts I10. | Adopt the async handler for exactly these two paths. |
| F4 | Low | Screen store is a single file, overwritten in place (`screen_store.c`); no read-back or second slot. | A power cut mid-write can lose the cached screen (falls back to the welcome screen). Contradicts I6. | Implement the two-slot + read-back + NVS-pointer design, or accept and amend I6. |
| F5 | Low | Bearer compare is `strcmp` (`httpd.c`). | Non-constant-time compare; a timing side channel in theory. Low risk on a plaintext trusted LAN. | Use a constant-time compare. |
| F6 | Low | `GET /` is public (health body) and `/*` returns an unauthenticated `404`. | Public alias exposes liveness; `404` exposes route existence. Neither returns data. Contradicts "only `/health` is public" (I8). | Remove the `/` alias or document it as an accepted public route; gate or normalise the `404`. |
| F7 | Low | `set_brightness` applies but does not persist across reboot. | A reboot resets brightness to 100%. Contradicts the "persisted in NVS" contract. | Persist the percent in NVS and restore at boot. |
| F8 | Low | No simulator / automated visual gate. | UI regressions are caught only by a human on the panel. | Build the `sim/` renderer and a `sim:check` pixel diff. |
| F9 | Info | `model.c` carries a dead static `patch_value()`; `model.c`/`model_json.c` used `strtod` without `<stdlib.h>`. | Host tests need `-Wno-unused-function`; the missing include is undefined behaviour on strict C. | **Fixed the missing `<stdlib.h>`** (behaviour-preserving). Remove the dead helper in a later cleanup. |
| F10 | Info | HA `ha_states` returns only `{"entity","state"}` for bound rows; `attr` is parsed but unused; arbitrary entities return `[]`. | The contract's `attrs`/any-entity read is not available. | Implement attribute extraction, or keep the contract narrowed (docs now say so). |
| F11 | Info | Event ring is RAM-only; history is lost on reboot (by design). | No durable audit trail. | Unchanged; documented and deferred. |
| F12 | Info | Home Assistant is unconfigured on the accepted unit. | M5's hardware acceptance check has not been run here. | Provision `CYDHA <url> <token>` and run the M5 checks. |

None of F1–F12 was exploited during this consolidation; none is a blocker for a trusted-LAN single-user
deployment, but F1 and F3 are the two a reviewer should weigh before exposing the device to a
semi-trusted agent or a busy client.

## What this consolidation changed

- Merged `docs/governance` and `ao/cyd4agents-5/app-v1` into `main`; resolved `.gitignore` as a union
  and confirmed no build binaries are tracked.
- Reconciled docs to the built behaviour (tool/route/result shapes, limits, module layout, store,
  HA, dev endpoints, milestone status and known gaps).
- Added `tests/` (clang + stubs), `scripts/fw-test.sh`, `scripts/check-secrets.sh`,
  `scripts/check-docs.py`, `.github/workflows/ci.yml`, and the matching `npm` scripts.
- Added the missing `<stdlib.h>` include in `model.c`/`model_json.c` (required for strict C / host
  tests; no behaviour change).

No firmware behaviour, device configuration or deployment was changed.
