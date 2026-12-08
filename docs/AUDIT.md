# Audit — integrated v3

Point-in-time security and code audit of the integrated tree: three finished worker branches merged
into `main` plus the glue that wires them (`ha_scenes` all-scenes listing, the heap guard and LED
hooks, and the M10 theme help). It follows the ten checks in [`PROCESS.md`](PROCESS.md). This session
was **local only**: no push, no PR. The firmware was built and flashed to the accepted board and
exercised; the image the board runs is the audited image.

> **Historical record.** This section documents the v3 audit at `7cf6559`/`68f6bfa` and the 0.1.0
> device evidence below. Its 18-tool count, rich `/health` body (`{fw,ip,heap,wifi,uptime}`) and
> always-available `/debug/*` describe that image, not 0.2.3 or 0.2.4; see the security quick-wins
> section and the 0.2.4 note at the end for the current state.

Branches merged on top of `main` (`7cf6559`):

- `ao/ha-scenes/root` (`9b93d57`) — `ha_scenes` lists every scene through one fixed `/api/template`.
- `ao/led-wifi-heap/root` (`9fcbcb6`) — state-driven RGB LED, WiFi recovery state and the heap guard.
- `ao/ui-polish/root` (`589c42b`) — M10 theme presets (slate/paper/contrast), symbol icons, status
  strip, modal/banner motion and 8-row scroll.

A follow-up local change on `main` (`68f6bfa`) fixed F16 / PLAN G13: MCP `tools/call` for `ask` and
`wait_for_answer` now runs on a short-lived task like the REST mirror. That image is the one flashed
at the end of this audit.

Commands run for this audit:

```
npm run fw:test        # 11 binaries, 618 checks, 0 failures
npm run sim:check      # 9 fixtures, 320x240, 0 pixels differ
npm run check:secrets  # clean
npm run check:docs     # clean (65 markdown files)
npm run fw:build       # Docker; image 1,465,360 bytes (0x165c10), ~30 % of 2.0 MB app free
```

## Ten-point checklist

| # | Check | Result | Evidence |
|---|---|---|---|
| 1 | No secrets | **pass** | `npm run check:secrets` clean. Only placeholders (`<ssid>`, `<ha-token>`, `<device-token>`). No tracked `.env`, `sdkconfig` or build binary. The device token and HA token were read from the 0600 files into shell variables and used only in `Authorization` headers; neither was printed. |
| 2 | Bearer gate | **pass** | `httpd.c` gates every handler including the catch-all. Exactly three public routes: `/health`, `/` (landing) and `/.well-known/mcp.json` (discovery), by [D14](decisions/D14-intentional-public-routes.md). `GET /mcp` is `405`; an unauthenticated unknown path is `401`; the bearer compare is constant-time (`cyd_ct_equal`). |
| 3 | Secrets only in NVS | **pass** | HA URL/token and the device token live in the `cyd` NVS namespace. No read path returns the HA token (`ha_config_get` reports only `hasToken`); a URL change while a token is stored requires the token in the same call. The HA token is never logged; `ha_scenes` and the LED/heap code touch no credential. |
| 4 | Bounded JSON | **pass with accepted deviations** | Body ≤ 4096, screen ≤ 3072, 8 rows, `theme` is an enum, field caps enforced; malformed/oversized input rejected whole (host-tested). Transport uses one checked per-request body (4 KB) and response (16 KB) allocation, freed on every path — accepted by [D13](decisions/D13-bounded-transient-allocations.md). The `ha_scenes` capture is a **4 KB static** buffer ([D15](decisions/D15-ha-scenes-fixed-template.md)). |
| 5 | No full framebuffer | **pass** | `BOARD_LCD_BUF_BYTES = 320×20×2 = 12,800`, `_Static_assert ≤ 15 KB`; no 320×240×2 allocation. PPM capture streams flushed bands through a static 6 KB chunk. |
| 6 | Async asks | **pass (F16 fixed)** | Every blocking wait clones the request with `httpd_req_async_handler_begin()`, runs on a short-lived task and always completes it: REST `POST /api/ask`, `POST /api/ask/{id}/wait` and `/api/events/wait`, and now an MCP `tools/call` for `ask` or `wait_for_answer`. `mcp_post()` classifies with one parse (`cyd_mcp_deferred_call()`), copies the id/arguments out of the body, and returns the worker; the task runs the unchanged `api.c` tool and builds the same JSON-RPC envelope through `cyd_mcp_tool_response()`. All other methods/tools stay synchronous, and a failed begin falls back to the synchronous path. |
| 7 | Per-entity HA | **pass (D15 exception)** | `ha.c` polls `GET /api/states/<entity>` per bound row, 5 s, ≤8, never the dump, 2 KB buffer. `ha_scenes` is the sole on-demand exception: one **fixed** `POST /api/template` with no caller input, a 4 KB capture, ≤48 scenes, never on a timer ([D15](decisions/D15-ha-scenes-fixed-template.md), amends I11). `ha_call` validates `domain`/`service` (`[a-z0-9_]+`) and `entity_id` (`[a-z0-9_.]+`). All HA I/O runs on the dedicated 8 KB `ha_http` task; the poller's screen snapshot is heap-allocated (F15). |
| 8 | Tests and simulator | **pass** | `npm run fw:test`: **11 binaries, 618 checks, 0 failures**, including the F16 classifier/parser in `tests/test_mcp.c`. `npm run sim:check`: **9 fixtures** at 320×240, 0/76800 pixels differ (the wrapped-question `modal-long` added). On device: all three themes captured via `/debug/screen.ppm` and differ. CI runs both. |
| 9 | Docs integrity | **pass** | `npm run check:docs`: 65 Markdown files, links/anchors/index clean. |
| 10 | Threat model current | **pass** | `threat-models/device.md` covers the three public routes, the fixed scene template (no injection surface), the heap guard, HA validation, write-only token and async waits. |

## Findings

| # | Severity | Finding | Status | Evidence / recommendation |
|---|---|---|---|---|
| F1 | Medium | `ha_call` interpolated `domain`/`service`/`entity_id` into the URL/body with only length bounds. | **fixed** (prior) | `cyd_ha_valid_name()` / `cyd_ha_valid_entity()`; host tests in `tests/test_ha.c`. |
| F2 | Low | HTTP/MCP allocated body/response per request; I3 said "never malloc". | **accepted** | Bounded, checked, freed; [D13](decisions/D13-bounded-transient-allocations.md). |
| F3 | Medium | `ask`/`wait_for_answer` held an HTTP worker; `/api/events/wait` polled on a worker. | **fixed (prior + F16)** | Async handler + short-lived task for the three REST routes, and now for the MCP `tools/call` `ask`/`wait_for_answer` path too (F16). |
| F4 | Low | Screen store was a single file, no read-back or second slot. | **fixed** (prior) | Two slots, inactive-slot write, read-back, NVS pointer; `tests/test_store.c`. |
| F5 | Low | Bearer compare was `strcmp`. | **fixed** (prior) | Constant-time `cyd_ct_equal`, host-tested. |
| F6 | Low | `GET /` was a public health alias; `/*` returned an unauthenticated `404`. | **superseded** (prior) | Landing page + discovery; catch-all gated. [D14](decisions/D14-intentional-public-routes.md). |
| F7 | Low | `set_brightness` applied but did not persist. | **fixed** (prior) | Persisted in NVS on both surfaces; restored after display init. |
| F8 | Low | No simulator or automated visual gate. | **fixed** (prior) | `sim/` + `sim:check`; **9** fixtures now (three themes plus the wrapped-question modal). |
| F9 | Info | Dead static `patch_value()`; missing `<stdlib.h>`. | **fixed** (prior) | Removed. |
| F10 | Info | `ha_states` returned only `state` for bound rows; `attr` unused. | **fixed / narrowed** (prior) | Fixed five-key `attrs` subset + direct entity read. |
| F11 | Info | Event ring is RAM-only. | **accepted / deferred** | By design (D05). |
| F12 | Info | Home Assistant unconfigured on the accepted unit. | **closed** | Configured at `http://<ha-host>:8123`; scenes/states/toggle exercised in this audit. |
| F13 | Medium | `ha_config_set` could change the HA URL without a token, forwarding the stored token to a new host. | **fixed** (prior) | URL change while a token is stored requires the token in the same call; no read path returns it. |
| F14 | High | With HA configured, the first `/api/ha/states` call overflowed the 6144-byte HTTP worker stack and corrupted the scheduler (`LoadProhibited` in `prvSelectHighestPriorityTaskSMP`). | **fixed** (prior) | All HA I/O on a dedicated 8 KB `ha_http` task; states snapshot heap-allocated; body captured via `HTTP_EVENT_ON_DATA`; `null` attributes treated as absent. |
| F15 | High | Three latent **device-only stack overflows** in the merged branches, all found on the first flash and fixed: (a) `cyd_app_show_welcome`/`show_ready` kept a second ~2 KB `cyd_screen_t` on the 6144-byte **main** task to preserve the theme, so boot rebooted in a loop; (b) `poll_once()` kept a ~3.7 KB `cyd_screen_t` on the 6144-byte **ha_poll** task, which overflowed on a failed/404 bound entity; (c) `/debug/screen.ppm` called `lv_refr_now()` on the 6144-byte **HTTP worker**, which overflowed rendering a 5-row/stepper screen. The wiring also double-counted the 16 KB transport buffer in the heap guard, so `ha_states` was refused after a PPM capture. | **fixed during integration** | (a) added `cyd_model_theme()` and dropped the second snapshot; (b) `poll_once` heap-allocates its snapshot; (c) the PPM capture runs on a dedicated 14 KB task (503 for a concurrent capture); and the heap guard now runs at the HTTP/MCP entry **before** the response buffer is allocated, so it sees the request's starting heap. Verified on hardware: boot, a 5-row theme screen, all three PPMs, HA sensor/scenes/toggle with no reboot. Host tests cannot catch task-stack depth; this is why the hardware flash is the gate. |
| F16 | Medium | An **MCP `tools/call` `ask`** ran its blocking wait synchronously on the single `esp_http_server` worker (`mcp_post()` → `cyd_mcp_handle()` → `cyd_api_call()`), so while it waited up to 25 s every other route was unreachable: `/health`, `/debug/screen.ppm`, `/debug/click`, a second `ask`. Encountered while exercising the 10 s-grace dismiss path with a curl capture/tap sent mid-call. I10/F3 described the **REST** async mirror; the MCP surface was never converted. | **fixed** | `mcp_post()` parses the body once, and only a non-notification `tools/call` whose name is `ask` or `wait_for_answer` is cloned with `httpd_req_async_handler_begin()`. The id and `arguments` are copied before the body is freed; a task on the same 6 KB `ASYNC_TOOL_STACK` pattern as REST runs the unchanged `api.c` tool, builds the response through the shared `cyd_mcp_tool_response()` (byte-identical envelope), sends it and always calls `httpd_req_async_handler_complete()`. A failed begin or allocation falls back to the synchronous path, and a failed task creation answers the clone once. Host tests cover the classifier, parser and envelope parity (`tests/test_mcp.c`). On device: a 25 s MCP ask left `/health` at 0.04–0.10 s, `tools/list` at 0.12–1.39 s (18 tools) and `/debug/screen.ppm` (230,415 bytes) answering; a second ask was rejected in 0.28 s with `another request is waiting for an answer`; the first returned the tapped option; client-disconnect and 10 s-grace cleanup left `pendingPrompt:null`; uptime climbed with no reboot. Recorded in [PLAN.md](PLAN.md) G13 and [MCP-API.md](MCP-API.md). |
| F17 | High | On a board with **no stored WiFi credentials**, `cyd_httpd_start()` opened its listening socket with no lwIP: `esp_netif_init()` and the default event loop were created inside `cyd_wifi_start()` *after* the credential check, so the station's early `ESP_ERR_NOT_FOUND` return skipped them. `socket()` then asserted in `tcpip_send_msg_wait_sem` ("invalid mbox") and the board aborted (`rst:0xc SW_CPU_RESET`) every ~2.6 s: logo → cached screen → white flash → logo. Reachable on every fresh board, on a board whose NVS was erased, and while the browser setup form is still writing config. The HA poller had the same latent exposure (a configured HA with no credentials would call `esp_http_client` with no stack). | **fixed** | `net/wifi.c` grew an idempotent `cyd_net_init()` (netif + default event loop) that `app_main()` calls before the station and the server and `cyd_wifi_start()` calls again as a no-op; `cyd_httpd_start()` refuses with a logged `ESP_ERR_INVALID_STATE` when `cyd_boot_net_ok(cyd_net_ready(), true)` fails, turning a future misordering into a refusal instead of a reset loop; `app_main()` starts the HA poller only when the station started (I15). Host: `tests/test_status_wifi.c`. On the reference unit (firmware **1,489,824 bytes, 0x16bba0**): NVS erased → one boot, 60 s alive, heap flat at 145,124 B, no reset; SPIFFS erased too (blank board) → welcome screen, 60 s alive; bogus SSID → server up at 1.7 s while unassociated, backoff 2/4/8/16/30 s, no reset over 45 s; NVS and SPIFFS restored → one boot, joined at 3.8 s, HA up at 7.7 s, heap flat at 86,364 B over 118 s, `device_status` `wifi`/`ha` true, bearer gate still `401`. Not a brownout (no `RTCWDT_BROWN_OUT_RESET`) and not a stack overflow (the panic names lwIP, with a backtrace through `httpd_server_init` → `app_main:132`). |

## Device verification (images flashed for delivery)

> The first table records the M10 integration image (**1,452,176 bytes**). The later ask-modal work
> (`ao/ask-modal` @ `4f06c10`) was flashed over it and builds to **1,464,432 bytes (0x165870)**, the
> extra being the Montserrat 10/12 fonts it bakes. The F16 follow-up below is the image flashed for
> this audit: **1,465,360 bytes (0x165c10)**.

| Check | Result |
|---|---|
| Build | `npm run fw:build`: image **1,452,176 bytes (0x162890)**, ~31 % of the 2.0 MB app free |
| Flash (`scripts/fw-flash.sh /dev/cu.usbserial-2014310`) | wrote + verified 1,452,176 bytes at 0x10000; hard reset OK |
| `GET /health` | `{"fw":"0.1.0","ip":"192.168.1.42","heap":56164,"wifi":true,"uptime":122}`; uptime climbed continuously, no reboot |
| MCP `initialize` | **pass** — `protocolVersion 2025-06-18`, `serverInfo.name cyd4agents` |
| MCP `tools/list` | **pass** — **18 tools**; `screen_set` carries `theme` enum `[slate,paper,contrast]` |
| `screen_get` after a themed `screen_set` | `{"title":"cyd4agents","theme":"slate","rows":2,"rev":10}` |
| `GET /api/ha/config` | `{"url":"http://192.168.1.10:8123","configured":true,"hasToken":true}` (no token) |
| `ha_scenes` | **3 real scenes**: `scene.office_all_off` (Lights off), `scene.office_work` (Work mode), `scene.office_teams` (Teleconf mode) |
| `ha_states sensor.niels_phone_battery_level` | `state:"72"`/`"74"`/`"76"`, `unit_of_measurement:"%"`, `friendly_name` present; worked **after** a PPM capture |
| `ha_call` reversible toggle (`light.desk_light`) | HA `off → on → off` (device `ha_states` matched each step; direct HA matched); light left **off** (its state at the start); no reboot |
| Themes (slate/paper/contrast) | `screen_set` returns increasing `rev`; `screen_get` echoes each theme; `GET /debug/screen.ppm` **200**, **230,415 bytes** each, **all three differ** by SHA-256; uptime increased, no reboot |
| `device_status` | `heap 35464, freeBlock 27648, wifi true, ha true, rev 10` (during a request; `/health` idle heap 56164) |
| `help` (screen) | guide includes the `theme` field and the slate/paper/contrast presets |
| Serial during all calls | no `Guru`, no `Rebooting`, no stack-overflow line; heartbeat `alive uptime=… heap=… free_block=…` |

### F16 follow-up image (MCP async asks)

| Check | Result |
|---|---|
| Build | `npm run fw:build`: image **1,465,360 bytes (0x165c10)**, 30 % of the 2.0 MB app free (+928 bytes over the modal image) |
| Flash (`scripts/fw-flash.sh /dev/cu.usbserial-2014310`) | wrote + verified 1,465,360 bytes at 0x10000; hard reset; boot returned with a fresh uptime, which then climbed **22 → 487 s** |
| MCP `ask` (25 s) + probes in flight | `/health` **200 in 0.039 s** and **0.097 s**; `tools/list` **200, 18 tools, 0.122 s / 1.388 s**; `/debug/screen.ppm` **200, 230,415 bytes** (`P6 320 240`) in 14.0 s — all while the ask was pending |
| Second MCP `ask` while the first waits | **200 in 0.282 s**, `isError:true`, `"another request is waiting for an answer"` — a second MCP request is processed mid-wait |
| Ask resolves on tap | `/debug/click {"id":"yes"}` → **200**; the pending call returned `{"promptId":2,"option":"yes"}` (`ASK_TOTAL 4.077 s`) |
| MCP `wait_for_answer` | prompt 9, 15 s window; `/health` answered during the wait; tap `yes` → returned `{"promptId":9,"option":"yes"}` in **2.313 s** |
| Timeout + 10 s grace | MCP `ask 1500 ms` returned `{promptId:3,timeout:true}`; `pendingPrompt` `{id:3}` immediately, `null` 11 s later; `prompt_expired` event `"Grace check?"`; `screen_get` restored the **Smilde** dashboard (`rev 1`) |
| Client disconnect | prompt 5 created, client left at 3 s; still pending after the 10 s call window, `null` after the grace with `prompt_expired` `"Disconnect cleanup #2?"`; idle heap back to **67,908 bytes**; no reboot |
| No pending prompt left | final `/api/device` → `"pendingPrompt":null`, heap 51,416 during the request (67,908 on `/health`) |

The LAN was lossy during this session (idle `/health` had intermittent timeouts), so the concurrency
proof relies on a second MCP request succeeding mid-wait plus in-flight `/health`, `tools/list` and
PPM responses, not on raw latency alone.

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

## Data-layer round (M11, local only)

A local-only data-layer change: new `climate`, `multi_status`, `scene_bar` and `message` rows, an
idempotent `screen_set`, climate/multi HA polling inside the ≤ 8-entity budget, a connected flag that
reflects any HA HTTP call, and `device_status.ssid`/`uptimeSec`/`haUrl`. **No push, no PR, no flash**;
this section records host verification only, so no device acceptance is claimed.

| Gate | Result |
|---|---|
| `npm run fw:test` | **12 binaries, 820 checks, 0 failures** (new model parser/writer/no-op, HA climate/multi/attribute/connected, device_status) |
| `npm run sim:check` | 9 fixtures, 0/76800 pixels differ beyond tolerance (the current renderer ignores the new row types by design) |
| `npm run check:secrets` | clean |
| `npm run check:docs` | clean (66 markdown files) |
| `npm run fw:build` | image **1,474,752 bytes (0x1680c0)**, 30 % of the 2.0 MB app free (+9,392 bytes over the F16 image) |

`cyd_screen_t` grew from 3,728 to 5,808 bytes (the compact per-row payload union). That is still too
large for the 6 KB main-task stack, so `app.c`'s welcome/ready builders now share one static screen
and the deferred debug-click handler uses a checked heap copy; the 10 KB LVGL task and the 6 KB HA
poller were not given a larger struct on the stack. This is the F15 class of defect, handled at the
source.

## Remaining findings

F11 (RAM-only event ring, by design) and the em-dash placeholder (`-`; the baked fonts lack the glyph,
recorded as an M10 known gap) remain as accepted deviations. **F16 is fixed**: an MCP `tools/call`
`ask`/`wait_for_answer` no longer holds the HTTP worker, and the host and device checks above are the
evidence. No credential is in the repository. F12 is closed. The heap guard's refusal path is
host-tested (thresholds) and code-reviewed; it was not forced on hardware because exhausting the heap
on a live device is not a safe test.

## M11 UI rendering round (local)

Follow-up to the data-layer round above: render the four dashboard rows, add the thermostat and
device-status sheets, and stop the 2 s heartbeat redrawing a static screen. Worked on
`ao/cyd4agents-25/ui-render` off `main` (`7a9389b`), merged into the local `main` checkout. **Local
only** — no push, no PR.

| Gate | Result |
|---|---|
| `npm run fw:test` | **13 binaries, 904 checks, 0 failures**, including the new `tests/test_ui_logic.c` (clamp/step, modal geometry, scene slots, message lines, formatters) |
| `npm run sim:check` | **16 fixtures**, 0/76800 pixels differ beyond tolerance (six new: climate, climate-modal, multi-status, scene-bar, message, status-modal, dashboard) |
| `npm run check:secrets` | clean |
| `npm run check:docs` | clean (66 markdown files) |
| `npm run fw:build` | image **1,482,096 bytes (0x169d70)**, 29 % of the 2.0 MB app free |
| flash | one image, offsets only (no `erase_flash`); NVS/SPIFFS preserved |

Device (192.168.1.42, fw 0.1.0), after flashing the built image:

- **Dashboard capture.** `screen_set` rendered a climate row, a two-cell `multi_status`, a four-button
  `scene_bar`, a `message` and a status row with no overlap or clipping. The poller filled the phone
  battery (`96` → `97 %`) and the climate current temperature; the target unit rendered `°C`. `rev`
  advanced only on real model changes.
- **Thermostat sheet.** `/debug/click {"id":"thermo"}` opened it; the PPM shows `Now 17.5 °C`, a
  `18 °C` target, −/＋ and Cancel/Apply. Plus then Apply changed real HA `climate.office_office`
  target `18.0 → 18.5`; reopening and stepping back restored `18.0`. No reboot (uptime continued).
- **Status sheet.** `/debug/click {"id":"status"}` opened the sheet showing SSID `home`, IP,
  firmware+rev, uptime, heap free/block, `Home Assistant up`, the HA URL and `Prompt none`. No token.
  The same id (or Close / backdrop) dismissed it and the dashboard returned.
- **No 2 s flicker.** A static screen (no entity-bound rows) held `rev = 11` across 12 s (uptime
  338 → 350) and two `/debug/screen.ppm` captures were byte-identical. A UART capture (DTR/RTS
  asserted) then showed exactly one `model: screen set:` line — the single set issued, `rev = 30` —
  and **0 boot lines**, with the heartbeat reporting `rev = 30` at uptimes 817/823/829 s. Nothing
  rebuilt during idle and the board did not reboot.
- **Themes / health.** Slate, paper and contrast all rendered and differed by 213k–230k bytes; no
  reboot. `device_status` reported `ha:true`; heap held at `31,668` free / `23,552` block over 13 s
  (above the 24 KB/18 KB guard floors), so the extra widgets did not leak.
- **No side effects.** The thermostat was restored to its original target; no light or scene was left
  changed; a normal slate dashboard is the final screen.

**Observation (data layer, pre-existing, out of scope).** `json.c`'s `read_escape()` turns a `\uXXXX`
escape above `0x7F` into `?`. The first capture used Python's default `ensure_ascii` escaping and
rendered `?C`; re-posting the same document with raw UTF-8 rendered `°C`. Raw UTF-8 round-trips, and
the baked fonts do carry `U+00B0`, so a future change could emit UTF-8 for code points below `0x800`
instead of degrading them. Recorded in [MCP-API.md](MCP-API.md#known-implementation-deviations); not
changed here because the data layer was frozen for this round.

---

## Security quick wins applied after the point-in-time review

A read-only review of `f8f86ff` (the security review produced separately for this project) found no
authentication bypass and rated the substantive items as hardening. Its low-risk fixes were applied
on top of `4e2d4e3` on branch `ao/security-quick-wins/root`. That round was local only; the changes
were then merged into `main` and shipped as **0.2.3** with a Docker release build and one hardware
flash.

| Finding | Change | Verification |
|---|---|---|
| **F-2** `/debug/*` shipped in production; `/debug/click` impersonates a tap | New Kconfig `CYD_ENABLE_DEBUG_ENDPOINTS` (default `n` in `firmware/main/Kconfig.projbuild` and `firmware/sdkconfig.defaults`). Both handlers, both `GATED()` wrappers and both route entries are inside `#if CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS`, so a release build registers no `/debug/*` route and contains no debug handler. `docs/DEVELOPMENT.md` documents the dev opt-in. | Release Docker build: generated `sdkconfig` has `CYD_ENABLE_DEBUG_ENDPOINTS` unset and the binary has no `/debug/` strings. On device, `GET /debug/screen.ppm` and `POST /debug/click` return **404** with the token (**401** unauthenticated via the gated catch-all). |
| **F-1** MCP heap-guard bypass via an escaped tool name | `mcp.c::tool_response_emit` re-checks `cyd_tool_is_heavy(name)` + `cyd_heap_guard_admit(name)` on the **decoded** name before allocating, and emits the guard message as an `isError` result. `mcp_post()` also re-checks the parsed name and returns the transport's existing `503 {"error":"insufficient memory (heap guard)"}`. | New host test in `tests/test_mcp.c`: `screen\u005fset` with the guard denying sets `isError:true`, contains the guard message and calls `cyd_api_call` **0** times; with headroom it runs exactly once. |
| **F-3** concurrent async waits | One atomic waiter slot (`cyd_wait_slot_take/release` in `httpd_helpers.h`) guards `run_tool_async` (`ask`, `wait_for_answer`), `events_wait_async` and `mcp_defer`. A second wait gets `503 {"error":"another blocking wait is in progress"}`; every failure path and both async tasks release the slot. | New pure take/release test in `tests/test_httpd_helpers.c`; device-verified in 0.2.3: a second concurrent `ask` returned `503 {"error":"another blocking wait is in progress"}`. |
| **F-5** `/health` fingerprinting | Public body trimmed from `{fw,ip,heap,wifi,uptime}` to `{ok,uptime}`. Detailed telemetry remains behind the bearer gate (`device_status`); discovery still names the MCP surface. | Device: `/health` returns only `{ok,uptime}`; the gated `device_status` carries fw/IP/heap/HA. |
| **F-6** secret-scan gap for the device token | `scripts/check-secrets.sh` now also flags `Bearer <16–64 hex>`, a `device_token` field, and any bare string of **exactly 32 hex** chars, while excluding the vendored flasher bundle. Hashes (40/64 hex) and the 34-digit fixture do not match. | `npm run check:secrets` clean on the changed tree. |

Commands run for this round:

```
npm run fw:test        # 14 binaries, 1199 checks, 0 failures
npm run sim:check      # 17 fixtures, 320x240, 0 pixels differ
npm run check:secrets  # clean
npm run check:docs     # clean (38 markdown files)
npm run fw:build       # Docker release; 1,489,088 bytes, 607,040 (29%) free
```

**Integration result (0.2.3).** The ESP-IDF release build compiled cleanly in Docker and was flashed
once with NVS/SPIFFS preserved. Verified on the accepted unit: fw 0.2.3; `/health` = `{ok,uptime}`;
19 tools and all 9 help row types; `screen_set`/`screen_edit`/`row_update`; slate/paper/contrast;
`ask` answered by a replayed tap on a temporary dev image; live HA and °C units; release `/debug/*`
absent (404 with token, 401 unauthenticated); uptime monotonic, no reboot. Heap: 88,636 free /
51,200 block on a 1-row idle screen and 74–81 KB free on a 5-row dashboard (the HA poll allocates
transiently); D16 records 85,324/59,392 on its build.

---

## 0.2.4 — browser onboarding card and DHCP hostname

Two branches merged into `main` for this release:

- `ao/flasher-onboarding/root` (`9e65b2b`) — the static setup page generates a 32-hex device token,
  keeps reading the serial port through the reboot to capture `joined "<ssid>" ip=<ip>`, and renders a
  connection card (IP, MCP URL, token copy, Claude Code/`mcpServers` snippets, local QR). Docs/flasher
  only; the firmware is untouched.
- `ao/dhcp-hostname/root` (`40c234d`) — the STA netif announces DHCP hostname `cyd4agents` (option 12),
  `device_status` and `/.well-known/mcp.json` expose `hostname`, and the status sheet shows
  `Network: cyd4agents (<ip>)`. D08 is revised: mDNS stays out (~50 KB static DRAM), the reservation
  MAC is documented.

Commands run for this round:

```
npm run fw:test                          # 14 binaries, 1201 checks, 0 failures
npm run sim:check                        # 17 fixtures, 320x240, 0 pixels differ
npm run check:docs                       # clean (70 markdown files)
npm run check:secrets                    # clean
node --test docs/flasher/setup.test.mjs  # 8 pass, 0 fail
npm run fw:build                         # release; 1,489,504 bytes, 607,648 (29%) free; 0 /debug/ strings
```

**Integration result (0.2.4).** The release image was flashed with NVS/SPIFFS preserved and the
published flasher artifact is that image. Verified on the accepted unit at `192.168.101.220`: fw
0.2.4; `/api/device` and `/.well-known/mcp.json` both report `hostname:"cyd4agents"`; SSID, HA config
and the device token were unchanged across the flash, and HA answered live (`climate.office_office`
at 17.0 °C); 19 tools; `help section=rows` returns all 9 row types; `screen_set` and `screen_edit`
(theme change, add/delete row) with the cached "Office" screen restored; slate, paper and contrast all
rendered; `/debug/*` absent from the release image (404 with a token).

The status sheet was captured from a temporary `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=y` image using
`POST /debug/click {"id":"status"}` and `GET /debug/screen.ppm`: it renders
`Network  cyd4agents (192.168.101.220)` on one line inside the card with no clipping. The release
image was then reflashed and re-verified (fw, hostname, 19 tools, `/debug/*` 404). Uptime increased
monotonically throughout with no reboot.

The router's own lease/hostname table cannot be read from this host, so the device's report of
`hostname` (and the DHCP option it sends) is the evidence available in this session; the reservation
MAC `78:1c:3c:2c:62:e4` is documented for the router-side step.

---

## 0.2.5 — unprovisioned boot fix and two-step onboarding

Two branches merged into `main` with `--no-ff` for this release:

- `ao/cyd-boot-loop/nvs-less-boot` (`0f19695`) — lwIP and the default event loop come up
  unconditionally and once (`cyd_net_init()` in `net/wifi.c`, called first in `app_main()` and
  idempotently inside `cyd_wifi_start()`); `cyd_httpd_start()` refuses with a logged
  `ESP_ERR_INVALID_STATE` instead of opening a socket with no stack; the HA poller starts only when
  the station did. Adds [I15](INVARIANTS.md) and F17 above.
- `ao/flasher-onboarding-2/root` (`13a11a6`) — the flasher page opens on a two-step flow (Step 1
  Flash, Step 2 Configure) behind a numbered rail, side by side on a desktop and stacked on a phone;
  a finished install or the CTA scrolls to the form and focuses the SSID. `docs/flasher` only; the
  firmware is untouched by it.

Commands run for this round:

```
npm run fw:test                          # 14 binaries, 1206 checks, 0 failures
npm run sim:check                        # 17 fixtures, 320x240, 0 pixels differ
npm run check:docs                       # clean (70 markdown files)
npm run check:secrets                    # clean
node --test docs/flasher/setup.test.mjs  # 8 pass, 0 fail
npm run fw:build                         # release; 1,489,824 bytes (0x16bba0), 29% free; 0 /debug/ strings
```

**Device verification (0.2.5).** The release image was flashed over 0.2.4 with NVS and SPIFFS
preserved, and the published flasher artifact is that image.

| Check | Result |
|---|---|
| Flash (`scripts/fw-flash.sh /dev/cu.usbserial-2014310`) | wrote + verified **1,489,824 bytes** at 0x10000, bootloader 26,048 B at 0x1000, table 3,072 B at 0x8000 |
| fw + credentials after the flash | `{"fw":"0.2.5","ssid":"ndoo-juu","wifi":true,"ha":true,"haUrl":"http://192.168.101.252:8123"}` with no re-provisioning: WiFi, HA config and the device token all survived |
| Dashboard | cached **"Office"** (slate; status + climate rows) restored on boot, `rev 1`, `pendingPrompt:null` |
| MCP | `tools/list` → **19 tools** |
| Release surface | `/debug/screen.ppm` → **404** with a token; `/api/device` without a token → **401** |

**The unprovisioned boot — the release's reason to exist.** NVS at `0x9000`/`0x6000` (24,576 B,
sha256 `d5f04d74…`) was read at 115200, the region erased with `erase_region`, and the console
captured for **65 s** from the reboot:

- exactly **one** `rst:` line: `rst:0x1 (POWERON_RESET)` — a normal cold boot;
- **no** `assert failed`, **no** `SW_CPU_RESET`, no `Guru Meditation`/panic, no
  `RTCWDT_BROWN_OUT_RESET`;
- the boot log reads `cyd4agents 0.2.5 boot` → `restored cached screen rev=1` (1,237 ms) →
  `tcp/ip stack ready` (1,536 ms) → `no credentials in NVS` → `httpd: HTTP + MCP listening on :80
  (26 routes)`;
- 11 heartbeats, uptime **0 → 60 s**, heap **145,152 → 145,156 B**, free block 110,592 B flat, `rev=1`,
  `wifi=down ha=down` (no join, as expected with no credentials), one boot banner in the whole
  capture;
- exactly one `generated api token:` line — a blank NVS produced a fresh token, by design.

This is the F17 failure gone: that image reset every ~2.6 s with `assert failed:
tcpip_send_msg_wait_sem … rst:0xc (SW_CPU_RESET)` on the same NVS-less condition. **It is not a power
supply fix.** A brownout would print `rst:0xf (RTCWDT_BROWN_OUT_RESET)` and none appeared; a larger
PSU changes nothing about a missing `esp_netif_init()`.

The NVS backup was then written back at 115200 and read back: 24,576 B, same sha256, `cmp` clean. The
board rejoined (`ssid ndoo-juu`, `wifi true`, `ha true`, HA URL intact), the stored device token was
accepted again, the "Office" dashboard returned at `rev 1`, and 19 tools were listed; a token-less
request still returned 401.

**Two-step onboarding page (0.2.5).** Served from `docs/flasher/` (the Pages root) and measured in
headless Chromium over CDP at two viewports:

| Check | Result |
|---|---|
| 1280×800 | `.flow` renders two 508 px columns; Step 1 and Step 2 both above the fold with the *Next: configure the board* CTA fully visible; `scrollWidth === clientWidth === 1280` |
| 390×844 | one 342 px column; Step 2 starts 16 px below Step 1 (**stacked**); all five inputs 304 px inside the card; `scrollWidth === clientWidth === 390`, no horizontal overflow |
| CTA (synthetic click) | at 390 it scrolls 726 px so Step 2 sits under the header, adds `is-active` and focuses `setup-ssid`; at 1280 nothing scrolls |
| Installer finish (synthetic `closed` with `_installState.state = "finished"`) | `install-state` → **Flashed**, `setup-step-state` → **Next**, rail current → **Configure**, same scroll + focus |
| `?demo=1` | connection card with the *Demo preview* badge, sample IP `192.168.1.42`, MCP endpoint, token and Copy buttons, Claude Code / `mcpServers` snippets, QR **SVG** rendered |
| Labels | hero `v0.2.5`, install card `cyd4agents 0.2.5 · 4 MB`, release link `Release v0.2.5`, `meta`/`og:description` at v0.2.5, `manifest.json` **0.2.5** |
| Console | no errors or warnings at either width |

No token was printed: the device token and HA token were read from the 0600 files into shell
variables and used only in `Authorization` headers; the captured blank-NVS boot log was inspected without
printing its token line.

## 0.2.6 — generic entity rows and `ha_entities`

Point-in-time verification of the entity-row feature on the accepted reference unit, built on
`450248b` plus the H2 tap-path commit `35b0593` (D17/I16). The feature pass was local; the 0.2.6 ship
pass at the end of this section pushed `main`, tagged `v0.2.6` and published it. The image the board
runs at the end of the pass is the **release** build (debug endpoints compiled out).

### Build and gates

| Gate | Result |
|---|---|
| `npm run fw:build` (release, `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=n`) | image **1,503,696 bytes (0x16f1d0)**, 0x91000 (28 %) of the 2.0 MB app free; **+13,872 bytes** over the 0.2.5 image (1,489,824) |
| `npm run fw:test` | **1,485 checks, 0 failures** across 16 binaries (new `tests/test_entity.c`; model, HA and API suites extended) |
| `npm run sim:check` | **22 fixtures**, 320×240, 0 pixels differ beyond tolerance |
| `npm run check:secrets` / `check:docs` | clean / clean (71 markdown files) |

The new code is ~0.9 % of the image: the 20th tool's description and input schema, the per-domain
template table, the entity sheet renderer, and the pure `model/entity.c` rules. No new task, no new
buffer, no per-row allocation; `ha_scenes` and `ha_entities` share one 4 KB template capture instead
of one each, so the tool's DRAM cost is zero.

### Host coverage added

- **`tests/test_entity.c`** — the 12-domain whitelist and prefix inference; the action → fixed service
  table for every domain (toggle, cover, lock, media, vacuum, scene, select, number); tone and display
  text mapping; number stepping/clamping; service bodies (`{"value":…}`, `{"option":…}`, entity-only).
- **`tests/test_model.c`** — entity-row parse, type-specific rejections (wrong domain, contradictory
  `domain`, options on a non-select, range on a non-number, JSON-breaking option, shared fields),
  number defaults and a writer → parser round-trip.
- **`tests/test_ha.c`** — `ha_entities` template per domain (domain literal embedded, no caller text),
  the bounded parser (pipes in names, two-field fallback, 48 cap, escaping), 400/503 mapping, the
  entity poll (state/tone/value/numeric, no rev churn, failed read keeps the last value), and a
  truncated-attributes body that still yields `state`.
- **`tests/test_api_device.c`** — the tool-level domain rejection and `limit` handling; `help` rows
  and tools sections fit the 4096-byte MCP result buffer.

### Device verification (dev image for taps, release image to finish)

The board ran a temporary image with `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=y` so `/debug/click` and
`/debug/screen.ppm` could drive and capture the sheets, then the release image was flashed and
re-verified. HA is the live instance at `http://192.168.101.252:8123`; the token was never printed.

**Discovery (`ha_entities`), all 12 domains, HTTP 200:**

| Domain | Entities | Domain | Entities |
|---|---|---|---|
| `light` | 12 | `switch` | 16 |
| `media_player` | 6 | `scene` | 3 |
| `select` | 11 | `number` | 2 |
| `fan` | 0 | `cover` | 0 |
| `lock` | 0 | `vacuum` | 0 |
| `input_select` | 1 | `input_number` | 0 |

An empty 200 is a valid empty list. `domain=climate` over MCP is a tool error naming the allowed
domains, before any request.

**Entity screen.** Seven rows: `light.desk_light`, `switch.wled_nightlight`,
`media_player.wall_tv`, `select.wled_color_palette` (four options), `number.wled_speed`
(0–255 step 5), `scene.office_work` and a status hint. After one poll cycle `screen_get` showed live
values (`off`, `off`, `playing`, `Default`, `5`, scene → `Ready`) with the mapped tones.

| Sheet / control | Device evidence |
|---|---|
| Light `On` / `Off` | `light.desk_light` off → **on** → **off**; tap request 0.405 s, `/health` immediately after 0.267 s |
| Switch `On` / `Off` | `switch.wled_nightlight` off → **on** → **off**; tap 0.095 s |
| Media `Play/Pause` | `media_player.wall_tv` playing → **off**; tap 0.124 s (see the incident below) |
| Select option | `select.wled_color_palette` selected **Default** (no state change); tap 0.128 s; four options render as a 2×2 grid, none behind a scroll |
| Number `+` / `−` | `number.wled_speed` **5 → 10 → 5**; tap 0.050 s |
| Scene sheet | rendered `Activate` and closed without activating (activating an office scene would change the house lighting and is not restorable from the panel) |

Every tap returned in ≤0.41 s and `/health` answered immediately afterwards, confirming the queued
`cyd_ha_call_async()` path rather than a blocking call (I16). The entity row's state updated
optimistically and the poller reconciled within one cycle. No reboot: uptime climbed across the run,
and the dashboard was restored to the original "Office" screen (same title, five rows) afterwards;
`light.desk_light`, `switch.wled_nightlight`, `select.wled_color_palette` and `number.wled_speed`
are back at their pre-test values.

**Release image final state.** `/.well-known/mcp.json` and `tools/list` advertise **20 tools**;
`GET /api/ha/entities?domain=light&limit=2` and `domain=number` return live entities over REST;
`/debug/screen.ppm` and `/debug/click` answer **404** (compiled out); the Office dashboard is
restored at `rev 1` after the flash; `heap` ≈ 80 KB, `freeBlock` 73 KB; `wifi` and `ha` true.

### Incident and partial coverage

- **The wall TV did not return to its original state.** `media_player.wall_tv` was `playing`; one
  `media_player.media_play_pause` moved it to `off`, and it then reported `unavailable`.
  `media_player.turn_on` and `media_player.media_play` were accepted by HA (`{"ok":true}`) but the
  entity stayed `unavailable`; the TV is unreachable from HA (the other media players stayed
  healthy). Restoring a cast session is not possible from the panel, and the device holds no HA
  token for direct investigation. This is a real state change caused by the media verification and
  it is reported, not hidden; the TV needs its physical remote.
- **Domains with no entities were not exercised**: `cover`, `lock`, `fan`, `vacuum` and
  `input_number` returned empty lists, so their sheets are covered by host tests and the simulator
  only. `scene` activation was deliberately not run (see above).
- **WLED lights overflow the 2 KB state capture.** `GET /api/states/light.wled` returns a >2 KB
  body; the parser now keeps `state` when the attributes tail is truncated, so an entity row on such
  a light works (`light.wled` direct read → `state:"on"`, `attrs:{}`). Before the fix the whole read
  failed. The full attribute set is still not available, by design.

### 0.2.6 ship verification (release image)

Shipped on `dbf5512` plus `ao/ha-entities/root` (`3fe854b`: H2 `35b0593`, then the entity commit) merged
with `--no-ff`; this pass pushed `main`, tagged `v0.2.6` and published the release. The board was flashed
with the **release** image only for the final state; a temporary `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=y`
build was used solely to inject the sheet taps and capture frames (the release image has no
`/debug/*`), then the release binary was reflashed and re-verified. Sizes and gates above were
re-measured on this tree and matched.

**Release state after the final flash.** `device_status` →
`{"fw":"0.2.6","ssid":"ndoo-juu","wifi":true,"ha":true,"haUrl":"http://192.168.101.252:8123"}` with no
re-provisioning; uptime climbed from boot, so no reset. `tools/list` returns **20 tools**
(`ha_entities` present, `ha_scenes` unchanged); discovery advertises `"tools":20`. The cached
**"Office"** dashboard (slate; status, climate, car, scene bar and message rows) restored at `rev 4`.
`/debug/screen.ppm` and `/debug/click` answer **404**, and an unauthenticated `/api/device` answers
**401**.

| `ha_entities` domain | Entities | Domain | Entities |
|---|---|---|---|
| `light` | 12 | `switch` | 16 |
| `media_player` | 6 | `scene` | 3 |
| `select` | 11 | `number` | 2 |
| `input_select` | 1 | `fan`, `cover`, `lock`, `vacuum`, `input_number` | 0 |

`GET /api/ha/entities?domain=light&limit=2` returned live entities over REST; an empty domain is a
valid empty list.

**Entity rows and sheets (dev image for tap injection, same source).** A seven-row screen
(`light.desk_light`, `switch.wled_reverse`, `media_player.wall_tv`, `select.wled_color_palette`,
`number.wled_speed`, `scene.office_work`, a status hint) rendered through
`/debug/screen.ppm`: label, live state and arrow per row, `unavailable` in the error colour. The poller
updated the rows without a rebuild (`screen_get` rev 5 → 13; values `off`/`off`/`unavailable`/`Default`/
`0`).

| Sheet | Tap sequence | Tap request | Result |
|---|---|---|---|
| Light | open → On → open → Off | 0.060 s / 0.172 s (opens 0.39 s / 0.83 s) | `light.desk_light` off → **on** → **off** (restored) |
| Switch | open → On → open → Off | 0.071 s / 0.090 s | `switch.wled_reverse` off → **on** → **off** (restored) |
| Select | open → Rainbow → open → Default | 0.087 s / 0.293 s | `select.wled_color_palette` Default → **Rainbow** → **Default** (restored) |
| Number | open → + → open → − | 0.133 s / 0.472 s | `number.wled_speed` 0 → **5** → **0** (restored) |
| Media | open → Close | 0.133 s | Play/Pause, Next and Previous render; not invoked |
| Scene | open → Close | 0.176 s | Activate renders; not invoked (not restorable) |

`/health` answered in **0.115 s** immediately after the light On tap, and a `/debug/screen.ppm`
capture taken with a sheet open rendered the frame (0.9–5.6 s for the whole full-frame stream), so the
LVGL task was never parked on the network call. The media sheet was left un-pressed because
`media_player.wall_tv` is `unavailable`, and the scene sheet because activating an office scene cannot
be undone from the panel; `switch.wled_nightlight` accepted `turn_on` but stayed `off` on this pass
(WLED device offline), so the switch sheet was verified with `switch.wled_reverse`.

**H2 black-hole test not run.** Pointing the device at a black-hole endpoint needs `ha_config_set`
with a new URL *and* the stored HA token in the same call (the firmware refuses a URL change without
it, so a device token cannot redirect the HA token); the live token is not available to this session
and must not be read out. H2 is therefore evidenced structurally (the tap queues a fixed job and
performs no HTTP on the LVGL task, `tests/test_ha.c`) and by the sub-0.5 s taps above instead of an
artificial stall.

**Credentials note.** `~/.config/cyd4agents/ha_token` is **stale** (HA answers `401` with it); the
device's NVS-held token works. The owner should refresh that file or re-onboard with the live token.
No token was printed in this pass.
