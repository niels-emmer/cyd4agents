# Audit — integrated v3

Point-in-time security and code audit of the integrated tree: three finished worker branches merged
into `main` plus the glue that wires them (`ha_scenes` all-scenes listing, the heap guard and LED
hooks, and the M10 theme help). It follows the ten checks in [`PROCESS.md`](PROCESS.md). This session
was **local only**: no push, no PR. The firmware was built and flashed to the accepted board and
exercised; the image the board runs is the audited image.

Branches merged on top of `main` (`7cf6559`):

- `ao/ha-scenes/root` (`9b93d57`) — `ha_scenes` lists every scene through one fixed `/api/template`.
- `ao/led-wifi-heap/root` (`9fcbcb6`) — state-driven RGB LED, WiFi recovery state and the heap guard.
- `ao/ui-polish/root` (`589c42b`) — M10 theme presets (slate/paper/contrast), symbol icons, status
  strip, modal/banner motion and 8-row scroll.

Commands run for this audit:

```
npm run fw:test        # 11 binaries, 585 checks, 0 failures
npm run sim:check      # 9 fixtures, 320x240, 0 pixels differ
npm run check:secrets  # clean
npm run check:docs     # clean (33 markdown files)
npm run fw:build       # Docker; image 1,464,432 bytes (0x165870), ~30 % of 2.0 MB app free
```

## Ten-point checklist

| # | Check | Result | Evidence |
|---|---|---|---|
| 1 | No secrets | **pass** | `npm run check:secrets` clean. Only placeholders (`<ssid>`, `<ha-token>`, `<device-token>`). No tracked `.env`, `sdkconfig` or build binary. The device token and HA token were read from the 0600 files into shell variables and used only in `Authorization` headers; neither was printed. |
| 2 | Bearer gate | **pass** | `httpd.c` gates every handler including the catch-all. Exactly three public routes: `/health`, `/` (landing) and `/.well-known/mcp.json` (discovery), by [D14](decisions/D14-intentional-public-routes.md). `GET /mcp` is `405`; an unauthenticated unknown path is `401`; the bearer compare is constant-time (`cyd_ct_equal`). |
| 3 | Secrets only in NVS | **pass** | HA URL/token and the device token live in the `cyd` NVS namespace. No read path returns the HA token (`ha_config_get` reports only `hasToken`); a URL change while a token is stored requires the token in the same call. The HA token is never logged; `ha_scenes` and the LED/heap code touch no credential. |
| 4 | Bounded JSON | **pass with accepted deviations** | Body ≤ 4096, screen ≤ 3072, 8 rows, `theme` is an enum, field caps enforced; malformed/oversized input rejected whole (host-tested). Transport uses one checked per-request body (4 KB) and response (16 KB) allocation, freed on every path — accepted by [D13](decisions/D13-bounded-transient-allocations.md). The `ha_scenes` capture is a **4 KB static** buffer ([D15](decisions/D15-ha-scenes-fixed-template.md)). |
| 5 | No full framebuffer | **pass** | `BOARD_LCD_BUF_BYTES = 320×20×2 = 12,800`, `_Static_assert ≤ 15 KB`; no 320×240×2 allocation. PPM capture streams flushed bands through a static 6 KB chunk. |
| 6 | Async asks | **pass over REST (F16)** | `POST /api/ask`, `POST /api/ask/{id}/wait` and `/api/events/wait` clone the request with `httpd_req_async_handler_begin()`, run on a short-lived task and always complete it. An MCP `tools/call` `ask` is still dispatched synchronously by `mcp_post()` and holds the single worker (F16, PLAN G13). |
| 7 | Per-entity HA | **pass (D15 exception)** | `ha.c` polls `GET /api/states/<entity>` per bound row, 5 s, ≤8, never the dump, 2 KB buffer. `ha_scenes` is the sole on-demand exception: one **fixed** `POST /api/template` with no caller input, a 4 KB capture, ≤48 scenes, never on a timer ([D15](decisions/D15-ha-scenes-fixed-template.md), amends I11). `ha_call` validates `domain`/`service` (`[a-z0-9_]+`) and `entity_id` (`[a-z0-9_.]+`). All HA I/O runs on the dedicated 8 KB `ha_http` task; the poller's screen snapshot is heap-allocated (F15). |
| 8 | Tests and simulator | **pass** | `npm run fw:test`: **11 binaries, 585 checks, 0 failures**. `npm run sim:check`: **9 fixtures** at 320×240, 0/76800 pixels differ (the wrapped-question `modal-long` added). On device: all three themes captured via `/debug/screen.ppm` and differ. CI runs both. |
| 9 | Docs integrity | **pass** | `npm run check:docs`: 33 Markdown files, links/anchors/index clean. |
| 10 | Threat model current | **pass** | `threat-models/device.md` covers the three public routes, the fixed scene template (no injection surface), the heap guard, HA validation, write-only token and async waits. |

## Findings

| # | Severity | Finding | Status | Evidence / recommendation |
|---|---|---|---|---|
| F1 | Medium | `ha_call` interpolated `domain`/`service`/`entity_id` into the URL/body with only length bounds. | **fixed** (prior) | `cyd_ha_valid_name()` / `cyd_ha_valid_entity()`; host tests in `tests/test_ha.c`. |
| F2 | Low | HTTP/MCP allocated body/response per request; I3 said "never malloc". | **accepted** | Bounded, checked, freed; [D13](decisions/D13-bounded-transient-allocations.md). |
| F3 | Medium | `ask`/`wait_for_answer` held an HTTP worker; `/api/events/wait` polled on a worker. | **fixed over REST (prior)** | Async handler + short-lived task for all three REST routes; MCP `tools/call` is still synchronous, recorded as F16. |
| F4 | Low | Screen store was a single file, no read-back or second slot. | **fixed** (prior) | Two slots, inactive-slot write, read-back, NVS pointer; `tests/test_store.c`. |
| F5 | Low | Bearer compare was `strcmp`. | **fixed** (prior) | Constant-time `cyd_ct_equal`, host-tested. |
| F6 | Low | `GET /` was a public health alias; `/*` returned an unauthenticated `404`. | **superseded** (prior) | Landing page + discovery; catch-all gated. [D14](decisions/D14-intentional-public-routes.md). |
| F7 | Low | `set_brightness` applied but did not persist. | **fixed** (prior) | Persisted in NVS on both surfaces; restored after display init. |
| F8 | Low | No simulator or automated visual gate. | **fixed** (prior) | `sim/` + `sim:check`; **9** fixtures now (three themes plus the wrapped-question modal). |
| F9 | Info | Dead static `patch_value()`; missing `<stdlib.h>`. | **fixed** (prior) | Removed. |
| F10 | Info | `ha_states` returned only `state` for bound rows; `attr` unused. | **fixed / narrowed** (prior) | Fixed five-key `attrs` subset + direct entity read. |
| F11 | Info | Event ring is RAM-only. | **accepted / deferred** | By design (D05). |
| F12 | Info | Home Assistant unconfigured on the accepted unit. | **closed** | Configured at `http://192.168.101.252:8123`; scenes/states/toggle exercised in this audit. |
| F13 | Medium | `ha_config_set` could change the HA URL without a token, forwarding the stored token to a new host. | **fixed** (prior) | URL change while a token is stored requires the token in the same call; no read path returns it. |
| F14 | High | With HA configured, the first `/api/ha/states` call overflowed the 6144-byte HTTP worker stack and corrupted the scheduler (`LoadProhibited` in `prvSelectHighestPriorityTaskSMP`). | **fixed** (prior) | All HA I/O on a dedicated 8 KB `ha_http` task; states snapshot heap-allocated; body captured via `HTTP_EVENT_ON_DATA`; `null` attributes treated as absent. |
| F15 | High | Three latent **device-only stack overflows** in the merged branches, all found on the first flash and fixed: (a) `cyd_app_show_welcome`/`show_ready` kept a second ~2 KB `cyd_screen_t` on the 6144-byte **main** task to preserve the theme, so boot rebooted in a loop; (b) `poll_once()` kept a ~3.7 KB `cyd_screen_t` on the 6144-byte **ha_poll** task, which overflowed on a failed/404 bound entity; (c) `/debug/screen.ppm` called `lv_refr_now()` on the 6144-byte **HTTP worker**, which overflowed rendering a 5-row/stepper screen. The wiring also double-counted the 16 KB transport buffer in the heap guard, so `ha_states` was refused after a PPM capture. | **fixed during integration** | (a) added `cyd_model_theme()` and dropped the second snapshot; (b) `poll_once` heap-allocates its snapshot; (c) the PPM capture runs on a dedicated 14 KB task (503 for a concurrent capture); and the heap guard now runs at the HTTP/MCP entry **before** the response buffer is allocated, so it sees the request's starting heap. Verified on hardware: boot, a 5-row theme screen, all three PPMs, HA sensor/scenes/toggle with no reboot. Host tests cannot catch task-stack depth; this is why the hardware flash is the gate. |
| F16 | Medium | An **MCP `tools/call` `ask`** runs its blocking wait synchronously on the single `esp_http_server` worker (`mcp_post()` → `cyd_mcp_handle()` → `cyd_api_call()`), so while it waits up to 25 s every other route is unreachable: `/health`, `/debug/screen.ppm`, `/debug/click`, a second `ask`. Encountered while exercising the 10 s-grace dismiss path with a curl capture/tap sent mid-call. I10/F3 describe the **REST** async mirror; the MCP surface was never converted. | **deferred (known gap)** | Send `/debug/*` probes **after** the call returns, or use the async `POST /api/ask` mirror when another call must overlap. Fixing it means async MCP dispatch, which changes the JSON-RPC response path and is out of scope for the modal merge. Recorded in [PLAN.md](PLAN.md) G13 and [MCP-API.md](MCP-API.md), and in the I10 note. |

## Device verification (final image flashed once for delivery)

> The table below records the M10 integration image (**1,452,176 bytes**). The later ask-modal work
> (`ao/ask-modal` @ `4f06c10`) was flashed over it and builds to **1,464,432 bytes (0x165870)**, the
> extra being the Montserrat 10/12 fonts it bakes. That modal image is what the device runs now; the
> merge into `main` changed `firmware/` **not at all**, so it is the same binary and no reflash was
> needed.

| Check | Result |
|---|---|
| Build | `npm run fw:build`: image **1,452,176 bytes (0x162890)**, ~31 % of the 2.0 MB app free |
| Flash (`scripts/fw-flash.sh /dev/cu.usbserial-2014310`) | wrote + verified 1,452,176 bytes at 0x10000; hard reset OK |
| `GET /health` | `{"fw":"0.1.0","ip":"192.168.101.220","heap":56164,"wifi":true,"uptime":122}`; uptime climbed continuously, no reboot |
| MCP `initialize` | **pass** — `protocolVersion 2025-06-18`, `serverInfo.name cyd4agents` |
| MCP `tools/list` | **pass** — **18 tools**; `screen_set` carries `theme` enum `[slate,paper,contrast]` |
| `screen_get` after a themed `screen_set` | `{"title":"cyd4agents","theme":"slate","rows":2,"rev":10}` |
| `GET /api/ha/config` | `{"url":"http://192.168.101.252:8123","configured":true,"hasToken":true}` (no token) |
| `ha_scenes` | **3 real scenes**: `scene.office_all_off` (Lights off), `scene.office_work` (Work mode), `scene.office_teams` (Teleconf mode) |
| `ha_states sensor.niels_phone_battery_level` | `state:"72"`/`"74"`/`"76"`, `unit_of_measurement:"%"`, `friendly_name` present; worked **after** a PPM capture |
| `ha_call` reversible toggle (`light.desk_light`) | HA `off → on → off` (device `ha_states` matched each step; direct HA matched); light left **off** (its state at the start); no reboot |
| Themes (slate/paper/contrast) | `screen_set` returns increasing `rev`; `screen_get` echoes each theme; `GET /debug/screen.ppm` **200**, **230,415 bytes** each, **all three differ** by SHA-256; uptime increased, no reboot |
| `device_status` | `heap 35464, freeBlock 27648, wifi true, ha true, rev 10` (during a request; `/health` idle heap 56164) |
| `help` (screen) | guide includes the `theme` field and the slate/paper/contrast presets |
| Serial during all calls | no `Guru`, no `Rebooting`, no stack-overflow line; heartbeat `alive uptime=… heap=… free_block=…` |

No token was printed: the device token and HA token were read from the 0600 files into shell
variables and used only in `Authorization` headers.

## What this integration changed

- Merged `ao/ha-scenes`, `ao/led-wifi-heap` and `ao/ui-polish` into `integration/m10` with `--no-ff`,
  then fast-forwarded `main`. `scripts/fw-test.sh` auto-merged as a **union** (the `test_theme` loop
  entry and the appended `test_status_wifi`); both suites run.
- Wired the heap guard at the HTTP/MCP entry for `screen_set`, `row_update`, the HA tools and
  `/debug/screen.ppm` (503 with `cyd_heap_guard_error()`), leaving reads ungated.
- Wired the LED hooks: an authenticated MCP `tools/call` and `presence` flash the agent LED; HA
  failures latch the error LED and a successful HA call clears it.
- Updated the `help` guide and the `ha_scenes` tool description for `theme`, the three presets and the
  all-scenes listing.
- Fixed F15 (three device-only stack overflows and the guard double-count).
- Added [D15](decisions/D15-ha-scenes-fixed-template.md), amended I11, and reconciled README, AGENTS,
  ARCHITECTURE, MCP-API, PLAN, DEBUGGING, DEVELOPMENT, DISPLAY-HARDWARE, PROCESS, SECURITY and the
  threat model.

## Remaining findings

F11 (RAM-only event ring, by design) and the em-dash placeholder (`-`; the baked fonts lack the glyph,
recorded as an M10 known gap) remain as accepted deviations. **F16** (an MCP `tools/call` `ask` holds
the single HTTP worker for its window; only the REST mirrors are async) is a newly recorded, deferred
gap — it does not affect the device's normal single-client use and is not fixed here. No credential is
in the repository. F12 is closed. The heap guard's refusal path is host-tested (thresholds) and
code-reviewed; it was not forced on hardware because exhausting the heap on a live device is not a
safe test.
