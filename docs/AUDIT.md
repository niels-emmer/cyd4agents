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
buffer, no per-row allocation; `ha_scenes` and `ha_entities` allocate the 4 KB template capture per
call and free it, so it is no longer permanent DRAM (H3, 0.2.7).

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

## 0.2.7 — memory headroom, coalesced persistence and review fixes

Three worker branches merged with `--no-ff` on top of `b637f27` (v0.2.6), plus a small `api.c`
error-mapping patch and a `ha.h` doc line applied during the ship pass:

| Merge | Branch | Commit |
|---|---|---|
| H3 idle static buffers → checked heap | `ao/h3-buffers/heap-buffers` (`bba122b`) | `e143999` |
| M2 coalesced flash writes, M3/M7 redraw signatures | `ao/flash-coalesce/root` (`86116c5`) | `5d6ccb0` |
| M8 `ha_states` OOM, L7 attribute budget, L6 contract docs | `ao/firmware-fixes/root` (`beb3a22`) | `fe1fafb` |

The three branches touched disjoint files except `api.c`+`ha.c` (the third) and none conflicted; the
api.c `ESP_ERR_NO_MEM` mapping and the `ha.h` `-2` comment were applied after the merges and before
the release build. The ship pass pushed `main`, tagged `v0.2.7` and published the release. The board
final state is the **release** image (debug endpoints compiled out).

### Build and gates

| Gate | Result |
|---|---|
| `npm run fw:build` (release, `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=n`) | image **1,506,832 bytes (0x16fe10)**, 0x901f0 (28 %) of the 2.0 MB app free; **+3,136 bytes** over the 0.2.6 image (1,503,696) |
| `npm run fw:test` | **16 binaries / 1,559 checks / 0 failures** (adds `test_model_oom`; store, UI-logic, HA and API suites extended) |
| `npm run sim:check` | **22 fixtures**, 320×240, 0 pixels differ beyond tolerance |
| `npm run check:docs` / `check:secrets` | clean / clean |

### H3 — idle static buffers moved to checked heap

Six file-scope buffers that were reserved for the life of the device but used only on rare paths are
now per-use checked allocations, freed on every path. No route, tool, limit or wire shape changed.

| Buffer | Bytes | Site | Lifetime |
|---|---:|---|---|
| boot cache | 4,096 | `app_main.c` | allocated for the restore, freed after `cyd_model_set_json`; failure shows the welcome screen and boot continues (I7) |
| capture RGB888 chunk | 6,144 | `ui/capture.c` | allocated per `/debug/screen.ppm` frame, freed on every exit |
| model write scratch (`cyd_screen_t`) | 5,808 | `model/model.c` | allocated under the model lock for `screen_set`/`screen_edit`, freed after the swap; failure returns `ESP_ERR_NO_MEM` and leaves the live screen, rev and struct generation untouched |
| serial provisioning (line / request / JSON scratch) | 2,402 | `net/provision.c`, `net/provision_json.c` | allocated per line or per parse and freed before the line completes |
| **Total removed from `.bss`** | **18,450** | | |

Only `s_error[96]` (the message `cyd_prov_parse` returns, which must outlive the per-call scratch) and
`s_token[65]` (the bearer gate's in-RAM token) stay static. The H3 branch also moves the 4 KB
`/api/template` capture shared by `ha_scenes`/`ha_entities` to a per-call allocation (below, the
third merge's H3 item), so the total permanent DRAM freed in 0.2.7 is 22,546 B.

`api.c` now maps a model `ESP_ERR_NO_MEM` to `CYD_API_UNAVAILABLE` (503) in both `screen_set` and
`screen_edit`, leaving every other rejection at `400`; the low-heap case is otherwise the heavy-tool
guard's 503. This closes the residual post-guard allocation-failure window (it had answered 400).

**Measured on the release image, debug endpoints off.** The values are the serial heartbeat
(`heap=` / `free_block=`), a spot sample that moves with WiFi init and the HA poller's existing
5.8 KB snapshot; the exact contract is the 18,450 B removed from static DRAM.

| Point | 0.2.6 heap / block | 0.2.7 heap / block | Delta |
|---|---:|---:|---:|
| boot 1 s, dashboard restored, WiFi down | 103,608 / 94,208 | 122,000 / 110,592 | +18,392 / +16,384 |
| idle 7 s, WiFi + HA up | 89,416 / 77,824 | 107,824 / 98,304 | **+18,408 / +20,480** |
| idle 13 s (during the HA 5.8 KB snapshot) | 79,668 / 77,824 | 98,408 / 94,208 | +18,740 / +16,384 |

The gain survived the merge and the M2/M3/M7 code growth. The pre-flash 0.2.6 unit read
**86,744 / 69,632** at a steady uptime, and the 0.2.7 unit settles at **105.5–107.8 KB free /
98.3 KB block** idle after WiFi + HA, so `device_status` under a live request (~91.4 KB / 90.1 KB)
is the transport's 4 KB pieces below steady state, exactly as before.

**Failure modes.** The model write path allocates under the model lock, frees after the swap on every
path, and returns `ESP_ERR_NO_MEM` with `"insufficient memory (screen copy)"` before parsing, so the
live model cannot be touched (`tests/test_model_oom.c` asserts the return code, message, unchanged
rev, unchanged struct generation and a byte-identical screen for both `screen_set` and `screen_edit`).
Boot falls back to the welcome screen. Capture returns before setting `s_active`, so no frame bytes
are emitted. A provisioning line is discarded whole on allocation failure.

### M2 — content-classified saves, coalesced to one write per second

`cyd_screen_store_save` now classifies each incoming document (both sides are canonical
`cyd_model_write_json` output) with a pure, host-tested scanner (`screen_store_logic.h`):

- **Structural** — a new screen, a row add/remove/retype, a title, theme, entity or action change, or
  an unparseable/foreign document — is written through the two-slot protocol before the call returns.
- **Value-only** — `value`, `on`, `tone`, climate live values (`current_value`/`target_value`/
  `current_unit`) and `multi_status` item values — is kept in a bounded 4096-byte store copy and
  written by a **1 s `esp_timer`** tick.
- **Identical** content (including a rev-only difference) is skipped: nothing is written, no `rev` is
  invented.

The tick runs on the **`esp_timer` task, never the LVGL task**, and adds no task stack. A store mutex
serialises saves and the tick; failing to take it on a tick simply retries next tick. The two-slot
write / read-back / NVS-pointer commit (I6) is unchanged and is now behind `store_write_doc`. A load
— boot restore and any later `cyd_screen_store_load` — **flushes a pending document first**, so a
reader never observes a stale slot. If the mutex or timer cannot be created, or the 4096-byte buffer
cannot be allocated, save degrades to the old synchronous write-through: coalescing is an optimisation,
never a durability requirement.

**Worst-case data-loss window: about one second.** A power cut inside the 1 s tick interval after a
value-only change can lose that change; the previously flushed document is intact (atomic slot swap),
so the device boots the last written screen. Structural changes lose nothing.

**Device evidence (release image).** 80 concurrent `PATCH /api/screen/row/out` value updates landed in
a 6.3 s window and produced **8** `store: screen cached in slot N` writes — one per timer tick, not one
per call; the host policy sim pins 200 `row_update`s to **2** writes. After the quiet window the board
was rebooted and `restored cached screen rev=1` returned the **last** burst value (`790`), proving the
deferred write reached flash. No power-cut test was run; the ~1 s window above is the design bound.

### M3 / M7 — redraw signature trimmed; the status sheet keeps its own freshness

The 2 s heartbeat rebuilds the dashboard only when the signature changes. The signature had hashed
`heap_kb`, IP, SSID and HA URL, none of which appear on the main screen — so a heartbeat that changed
only free memory forced a full `cyd_screen_t` snapshot and rebuild every 2 s. Now (`ui_sig_logic.h`):

- the **main** signature hashes only the strip/badge state (`wifi`, `ha`) with `cyd_ui_main_status_sig`;
  heap, uptime, SSID, IP, hostname and HA URL are gone.
- the **status sheet** has its own rebuild signature (`cyd_ui_sheet_rebuild_sig`) over what changes its
  layout/identity — wifi, ha, prompt presence/id, SSID, IP, hostname, firmware, HA URL.
- **M7:** the sheet signature no longer includes the model `rev`, which changed for row values the
  sheet never displays; the sheet instead **refreshes heap/free-block/uptime/rev in place**
  (`refresh_status_modal_values`) while open, so it stays fresh without a 2 s delete/recreate.

**Device evidence.** A truly static screen (three unbound rows) held `rev 6` across a 10 s window with
no rebuild churn; a real `row_update` still applied (`rev 8 → 9`, value and tone changed). The
in-place sheet refresh is covered by `tests/test_ui_logic.c` (which pins the signature inputs); a
release image has no `/debug/click`, so opening the sheet needs a physical tap and was not
tap-verified in this pass.

### M8 / L7 / L6 — `ha_states` OOM, attribute budget, contract docs

| # | Finding | Status | Evidence |
|---|---|---|---|
| M8 | `cyd_ha_states_json()` allocated a ~5.8 KB bound-screen snapshot; on failure it wrote `[]` and returned 0, which `ha_states_call()` rendered as a valid empty array — indistinguishable from "no bound entities". | **fixed** | A snapshot-allocation failure now returns a distinct **-2** (`HA_STATES_ERR_OOM`); `ha_states_call()` maps it to `503` / `isError` with `out of memory reading bound entities`. The explicit-entity `-1` semantics are unchanged. Host tests inject the failure (`tests/test_ha.c` the -2 code and explicit-path isolation; `tests/test_api_device.c` the -2 → `CYD_API_UNAVAILABLE` mapping). `include/ha.h` documents -2. |
| L7 | `cyd_ha_format_state_entry()` built the attribute object into `char attrs[448]`, an intermediate budget that could in principle omit `min_temp`/`max_temp`/`target_temp_step` when a long `friendly_name` + `unit` crowded it. | **fixed** | The entry is formatted directly into `out`; an entry either carries every present attribute or is refused whole, so it can never emit a valid-but-incomplete object. The fixed subset is 8 keys, all able to appear together (worst-case escaped entry ~386 B, far inside the 4 KB result). Host test: max-length escaped friendly name + max-length unit + the full climate set assert all eight keys. |
| L6 | The `status` row table in `docs/MCP-API.md` and the `help section=rows` string said `attr` is polled, while `poll_once()` reads `attr` only for `multi_status` items. | **fixed (docs/help only)** | Both now say a `status` row's `attr` is accepted but ignored by the poller. No polling code changed. |
| H3 | `static char s_template_body[4096]` was permanent `.bss` idle except during `ha_scenes`/`ha_entities`. | **fixed** | The 4 KB `/api/template` response capture is allocated per call by both tools (heap-guarded) and freed on success, empty, HTTP failure and parse failure; a failed allocation is the existing `-1` structured error. `s_state_body` (2 KB, always needed) is untouched; the template source stays a compile-time constant (D15). Host tests inject the allocation failure for both tools. |

**Device evidence.** `ha_states {entity:"climate.office_office"}` returned
`friendly_name:"Office"`, `current_temperature:19.00`, `temperature:18.00`, `min_temp:5.00`,
`max_temp:25.00`, `target_temp_step:0.50` — no dropped attribute. The bound path
(`ha_states {}` → one entry, `climate.office_office`) works. **M8 OOM is host-tested only**; the live
heap was not exhausted on the device.

**Final state (release image).** `device_status` → `{"fw":"0.2.7","ssid":"ndoo-juu","wifi":true,
"ha":true,"haUrl":"http://192.168.101.252:8123"}` with **no re-provisioning**: WiFi, HA config and the
device token all survived the flash. `tools/list` returned **20 tools** and discovery advertises 20.
The **"Office"** dashboard (5 rows, slate) restored at boot (`restored cached screen rev=1`) and was
left in place. `/debug/screen.ppm` and `/debug/click` answer **404** with a token, an unauthenticated
`/api/device` and unknown path answer **401**, and `GET /mcp` is **405**. No token was printed.

**Not verified.** The pre-existing 0.2.6 credential note stands: `~/.config/cyd4agents/ha_token` was
stale in the 0.2.6 pass and was **refreshed before this pass** (HA calls succeed), so the device's
NVS token and the file now agree. The status-sheet in-place refresh was not tap-verified (release
image, no `/debug/click`); a power-cut was not simulated.

## 0.2.8 — climate row leading icon

The climate row now leads with the same 8×8 circular dot the status row already renders, followed by
the label in a shared flex group (6 px gap, vertically centred on the 18 px label). Before this change
only the status card carried a leading marker.

- **Ball, not a thermometer.** LVGL 9.6's stock symbol set has no thermometer glyph. Its closest
  candidates are `LV_SYMBOL_TINT` (a water droplet — reads as humidity) and `LV_SYMBOL_CHARGE` (a
  lightning bolt — power/charging); neither is a thermometer, and a real glyph would need a custom
  bitmap, which the no-PSRAM / M10 "no bitmaps" rules exclude. The ball is the honest fallback.
- **Accent, not tone.** The status dot encodes availability (`tone`, green = ok). On a climate card a
  green dot would falsely read as "online", so the climate dot uses the theme **accent** — the same
  colour as the row's target value and arrow — marking it as the climate category / interactive
  target. Tone colouring is untouched.
- **Reusable form.** The dot+label group is extracted as `build_title_group()` in `ui.c`; the climate
  row is its first caller, so another row type can adopt the same treatment in one line. Only the
  climate row was restyled in this change.
- **No interaction change.** The dot clears `LV_OBJ_FLAG_CLICKABLE` (as the status dot does), so the
  whole row still taps through to the thermostat sheet. No schema, screen field, tool or font change.

**Evidence (gates).** `npm run sim:check` passes 22 fixtures. Only `dashboard` and `climate` references
moved (615 and 1137 pixels, confined to the climate row band); `climate-modal` is unchanged (the sheet
covers the row). Slate, paper and contrast fit `Living room` + `17.5 °C` + `18 °C` + arrow inside
320 px. `npm run fw:test` (16 binaries / 1,559 checks / 0 failures), `check:docs` and `check:secrets`
are clean. `npm run fw:build` with `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=n` produced **1,506,944 bytes
(0x16fe80)**, 0x90180 (28 %) of the 2.0 MB app partition free — **+112 bytes** over the 0.2.7 image
(1,506,832).

**Evidence (device, shipped 0.2.8).** The release image was flashed once from the branch head.
`device_status` reported `fw:"0.2.8"`, `ssid:"ndoo-juu"`, `wifi:true`, `ha:true` with no
re-provisioning, and `tools/list` returned **20 tools**. The **"Office"** dashboard (5 rows, slate,
`rev 1`) restored at boot; idle heap was ~101.8 KB free / 92 KB block, in line with 0.2.7. With a
token, `/debug/screen.ppm` and `/debug/click` answered **404**.

A temporary development image (`CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=y`, 1,508,944 bytes) was flashed to
see the glass: a 320×240 `/debug/screen.ppm` capture shows the accent dot to the left of **Office** on
the climate row, and the row still fits `17.9` + `18 °C` + arrow with no clipping or ellipsis.
`/debug/click {"id":"thermo"}` opened the thermostat sheet (`Now 17.9`, target `18 °C`, −/+, and
Cancel/Apply), `thermo-cancel` dismissed it, and no Apply was sent, so no HA target changed. The
**release** image was re-flashed afterwards; the dashboard restored and `/debug/*` is 404 again. No
token was printed.

## M14 review — docs, code, security (2026-12-26)

A three-part review of the M14 range (`32569ee..7c18899`: durable event journal, timer row +
scheduled alerts, `ha_event` action, display policy, clock row + `device_status` time, footer
date-time), run on the accepted unit after the six feature PRs merged. Method: a docs-drift audit
against the code and the live device, a code review of the whole range (the `@reviewer` subagent
plus a read-through of every changed module), and the ten-check security audit from
[`PROCESS.md`](PROCESS.md) done directly on the tree (the `@security-auditor` subagent produced no
usable output this session, so every check below is backed by a command or a file review rather
than by a delegation). Deliverables: one docs/fix PR (`fix/m14-review`) with decisions
[D24](decisions/D24-journal-flush-off-lvgl-task.md), the fixes below, and the docs sweep.

### Findings fixed in this review

| Severity | Finding | Fix |
|---|---|---|
| High | **I17 regression:** `cyd_events_add()` appended to the SPIFFS journal synchronously, and tap handlers call it on the **LVGL task** (a flash write, plus a ~6.6 KB compaction every 65th event) — the exact stall I17 forbids | `cyd_events_add` writes only the RAM ring; `cyd_events_flush()` appends/compacts from the 500 ms housekeeping tick; `events_get` already merged un-flushed ring events (D24). ≤ ~500 ms / ≤ 16 events at risk on a power cut, documented in MCP-API/DEBUGGING |
| High | `cyd_ui_set_status()` copied `s_status` on the heartbeat without the LVGL lock while the renderer and the new 1 Hz clock/footer tick read it (`tz_offset_min`, wifi/ha) | copy under `lvgl_port_lock` (heartbeat retries next tick if busy) |
| Medium | `cyd_ui_set_theme_override()` did not repaint; it relied on the heartbeat's subsequent `cyd_ui_sync` | setter calls `cyd_ui_sync(false)` after unlocking |
| Medium | `cyd_events_log_enable()` ran **after** `cyd_events_start()` and reset the ring, so an event added in the boot window could be wiped and its seq reused | the housekeeping task starts after the journal replay |
| Medium | `events_get` `since` permanently hides pre-sync (`at == 0`) events for a cursor that only advances by `since` | documented (MCP-API argument table, tool description): read them with `afterSeq`; a `since` filter only matches events with `at` |
| Medium | `display_config` with `quiet:false` plus `quietFrom`/`quietTo` in one call enables quiet (window fields win) | documented in MCP-API and the tool description (kept: setting a window means enabling it) |
| Low | `row_update {on}` was accepted on timer/clock rows (mutating a field the parser rejects, bumping rev) | `has_on` added to the timer/clock label-only guard |
| Low | A pause tap at/after a timer's deadline set DONE and swallowed the `timer_done` alert/event | PAUSE with zero remaining leaves the timer RUNNING; the tick completes it and emits `timer_done` |
| Low | `/api/events` `after`/`since` accepted values that overflow `strtol` as `LONG_MAX` | `errno == ERANGE` rejected with `400` |
| Low | `events_tick` stack (3072 B) held a ~720 B `cyd_row_t` copy alongside prompt locals | stack raised to 4096 B |
| Low | Compaction's remove-fallback called `remove(s_path)` while the old journal handle was still open | the fallback closes the old handle before removing |
| Low | `cyd_display_policy_set()` accepted an equal quiet window (API rejected it; a direct caller could store one that loads disabled) | rejected in the policy layer too |
| Docs | Stale claims: README "event history is in RAM" and an 11-row/20-tool list; `firmware/README.md` said 19 tools and 5 row types; AGENTS said 20 tools / D01–D17 / I1–I16; INVARIANTS I13 said 20 tools; DEVELOPMENT said 20-tool and 23 fixtures; PLAN M14 counts/order; MCP-API rows guide size (3.0 → 3.5 KB measured); threat model said "Event data: RAM only" and described SNTP impact for messages only; SECURITY lacked the outbound-event, display-policy and flash-wear entries; CHANGELOG fixture counts/blank line | all corrected in the same PR; new DEBUGGING entries for clock/footer, quiet hours, timer reset, `display_config` 400 and `ha_event` failure |

Accepted without change (documented): `since` vs pre-sync events; NVS multi-key write is
best-effort (same as brightness/HA config); `events_get` reads the journal under the events lock
(human-paced, ≤ 6.5 KB); a token holder can write NVS repeatedly (flash wear, no new capability);
`row_update` serialises label changes to a running timer without touching its runtime state.

### Security audit (ten checks)

```
Security gate: PASSED (no critical/high findings)
```

| # | Check | Result | Evidence |
|---|---|---|---|
| 1 | No secrets | pass | `npm run check:secrets` clean; new NVS keys (`tz_min`, `dq_*`, `th_*`) are non-secret; journal/event data carries row/kind/data/at only; no token in logs (grep of new `ESP_LOG*` lines) |
| 2 | Bearer gate | pass | Route table enumerated: 31 entries in a dev build — 3 public (`/health`, `/`, `/.well-known/mcp.json`), `GET /mcp` 405 (pre-existing, documented), **27 gated** incl. the new `GET`/`POST /api/display`, the new routes are wrapped by the same `GATED()` gate, catch-all gated, `max_uri_handlers=40` with registration-error logging |
| 3 | Secrets only in NVS | pass | No credential field added to the screen/action/policy/event schema; `display_config` returns no secret; `device_status` adds only `time`/`synced`/`tzOffsetMin` |
| 4 | Bounded JSON | pass | `seconds` strict 1..86400; `showDate` bool; `ha_event` event `[a-z0-9_]+` ≤24, string-only data ≤40 JSON-escaped into a worst-case buffer; `alert.at` non-negative, ≤24 h, synced clock; `display_config` strict presence/types/ranges (`args_has`); `/api/events` digits-only + ERANGE; journal treated as untrusted on load (magic/size/count/NUL/seq!=0); tests green |
| 5 | No full framebuffer | pass | No new draw buffer; clock/footer/timer are LVGL labels; policy changes backlight PWM + theme preset only |
| 6 | Async waits | pass | Unchanged (I10); a pending prompt overrides quiet brightness (pure-logic tested) so an `ask` cannot be hidden |
| 7 | Per-entity HA | pass | Poller unchanged and skips timer/clock rows (no entity); `ha_scenes`/`ha_entities` remain the fixed-template exceptions; `ha_event` posts only to the configured HA endpoint |
| 8 | Tests and simulator | pass | `npm run fw:test`: 20 binaries, 0 failures (`test_events` 246, `test_timer` 94, `test_action` 24, `test_ha` 377, `test_display_policy` 65, `test_api_device` 153, `test_clock` 35, `test_ui_logic` 93, `test_mcp` 114, …); `npm run sim:check`: 27 fixtures, 0 px; device evidence below |
| 9 | Docs integrity | pass | `npm run check:docs`: clean, 46 markdown files (D24 indexed, README anchor updated) |
| 10 | Threat model current | pass | `docs/threat-models/device.md` + `SECURITY.md` updated: journal asset (SPIFFS, unattributed), display-policy config, `ha_event` outbound rule, SNTP impact widened to clock/footer/quiet-hours/scheduled alerts (all UX metadata; timer deadlines and lifetimes stay monotonic), NVS-wear/flash-write accepted risk, mitigations 7–8 |

### Gate evidence

- `npm run fw:test` — 20 host binaries, 0 failures.
- `npm run sim:check` — 27 fixtures, 0 px differ.
- `npm run check:docs` — clean (46 files); `npm run check:secrets` — clean.
- `npm run fw:build` — release image **1,533,632 B** (`0x1766c0`), ~27 % of the 2.0 MB app partition
  free; exit 0.

### Device evidence (accepted unit, review-fix build)

- Flashed the review-fix release image (`1,533,632 B`, hash verified); booted, `synced:true`,
  heap 96,572 B / largest block 90,112 B, HA up, cached "Office" screen (5 rows, slate) restored.
- **Durable event journal across a real reboot:** a device-generated event (`ask` timeout → prompt
  answered on the panel → `{"seq":1,"ts":60628,"at":1798290813,"row":"prompt","kind":"answer",
  "data":"ok"}`) was returned by `events_get` **after a hard reset** (`esptool ... flash_id`
  resets the chip), with `nextSeq:2` — the journal replay and `seq` continuity are verified on
  hardware, and `ts`/`at` survived.
- `{"tzOffsetMin":60}` via `POST /api/display` persisted across that reboot (`device_status`
  `tzOffsetMin:60`), and device local time matched the host to the second.
- **Human confirmation (2026-12-26):** after the review-fix image was flashed, the human confirmed
  the display on the panel is okay — the footer date-time and clock-row rendering are accepted on
  the glass (D10; PLAN acceptance row 30 visual part). **Still pending:** the timer sheet
  interactions, a scheduled `alert {at}` firing, a real `ha_event` automation, and quiet-hours
  dimming / night-theme appearance on the glass (PLAN rows 26–29) — proven by host tests, simulator
  references and the API surface where applicable, but needing one interactive/HA check. The
  firmware version string still reads `0.2.8` (feature PRs do not bump it).
