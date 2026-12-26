# Development

Toolchain, build, flash, provision, and how to test the device over the LAN. **Status: implemented
for `fw:build`, `fw:flash`, `fw:test`, `sim`, `sim:check`, `check:secrets` and `check:docs`.
`provision` does not exist yet.** The commands below are the ones that actually run.

## What runs where

| Task | Runs on | Why |
|---|---|---|
| Compile firmware | Docker container `espressif/idf:release-v6.2` | ESP-IDF is a ~2 GB toolchain; pinning the image pins the compiler |
| Flash firmware | Host, with `esptool` | Docker cannot see `/dev/cu.usbserial-*` on macOS |
| Provision WiFi/HA/token | Host, over the serial console | One-time NVS writes |
| Host module tests | Host, `clang` | Pure logic must be testable without hardware |
| Simulator | Host, LVGL + clang | Visual diff in CI, no board |

## Prerequisites

- **Docker** (Desktop or equivalent) with the pinned image pulled.
- **Node ≥ 22** for the dev scripts. The prior project ran on Node 26.7; the scripts should target the
  oldest supported LTS, not a feature of the newest.
- **`esptool.py`** on the host (`pipx install esptool`), not inside the container.
- **`clang`** and **`curl`** for the host module tests and the simulator (`sim/build.sh` fetches
  LVGL 9.6.0 at the pinned tag); **`cmake`** only for the simulator build.
- A CYD board on USB, and a **2.4 GHz** WiFi network.
- For Home Assistant (M5): HA on the LAN, reachable over **plain HTTP** on `:8123`, and a long-lived
  token.

## Build the firmware

```sh
npm run fw:build
```

`scripts/fw-build.sh` copies the sources into a **container volume** (not a bind mount), deletes any
stale `sdkconfig` before and after the copy, runs `idf.py build`, and copies the artifacts back to
`firmware/build/`. The bind-mount ban is not style: Docker Desktop on macOS truncates files written
in parallel to a bind mount, and the symptom is `ranlib: file truncated` on a source tree that is
fine on the host.

The build regenerates `sdkconfig` from `sdkconfig.defaults` every run, because a persisted
`sdkconfig` silently ignores the defaults. Commit the defaults; never commit `sdkconfig`.

## Flash

```sh
npm run fw:flash                 # autodetect /dev/cu.usbserial-*
npm run fw:flash -- /dev/cu.usbserial-1420
```

The script flashes, at the offsets `partitions.csv` implies:

| Image | Offset |
|---|---|
| `bootloader.bin` | `0x1000` |
| `partition-table.bin` | `0x8000` |
| `cyd4agents.bin` | `0x10000` |

These are the offsets `scripts/fw-flash.sh` passes to `esptool.py`; an ESP32 bootloader lives at
`0x1000`, not `0x0`.

There is no OTA partition; a USB flash is the only update path (I12). If the board is silent after
flashing, read [`DEBUGGING.md`](DEBUGGING.md#the-device-is-silent-no-serial-output-at-all) — the CH340
DTR/RTS combination is the usual cause, not the image.

## Provision

There is **no `provision` script yet.** Open the console at 115200 (one process only; opening the
port resets the board) and type the lines:

```
CYDPROV {"ssid":"<ssid>","password":"<passphrase>","ha_url":"http://homeassistant.local:8123","ha_token":"<ha-token>","device_token":"<device-token>"}
CYDWIFI <ssid> <password>                            # legacy, no spaces allowed
CYDHA http://homeassistant.local:8123 <ha-token>     # optional
CYDTOKEN <device-token>                              # optional; 16..64 chars
```

`CYDPROV` is the line the browser flasher's setup page sends: one JSON object with any subset of
`ssid`, `password`, `ha_url`, `ha_token` and `device_token` (at least one; `ssid` and `password`
together). Fields are bounded — SSID ≤ 32, password ≤ 64, URL ≤ 96 and plain `http://`, HA token
≤ 512, device token 16..64 hex — and an invalid document is refused whole with a reason on the console
and nothing stored. It applies every value through the same NVS path as the legacy lines, prints
`provisioned wifi=<0/1> ha=<0/1> token=<0/1>` and reboots itself. `CYDRESTART` reboots on demand.
The line buffer is 1024 bytes; a longer line is discarded rather than parsed in part.

The device stores them in NVS and prints the address it reports on the next boot:

```
joined "<ssid>" ip=192.168.1.42 http://192.168.1.42/mcp
```

If no token was ever set, the firmware generates a 32-hex-character token and prints
`generated api token: …` once; use that as `<device-token>`. A `CYDTOKEN` line shorter than 16 or
longer than 64 chars is rejected with a warning.

The board also announces the DHCP hostname `cyd4agents` (option 12), so its lease usually shows that
name and `cyd4agents.lan` resolves where the router registers leases in local DNS; reserve MAC
`78:1c:3c:2c:62:e4` so the address is stable. There is still **no mDNS** in v1 (D08), so the IP
printed above is always the fallback. Re-provisioning is the fix for a typo; there is no captive
portal. The browser flasher does that job: it generates a 32-hex device token and, after the reboot,
reads `joined "<ssid>" ip=<ip>` to show a connection card (IP, MCP URL, token, agent snippets, QR).
A board with no stored credentials
boots to the cached screen (or the compiled welcome screen on a blank SPIFFS) and stays up while you
type: lwIP is initialised unconditionally before the HTTP server (I15, F17), so there is no reset loop
to work around.

Home Assistant can also be configured at runtime without opening the serial console, which is the
normal way an agent or a script provisions it after onboarding:

```sh
curl -s -X POST http://<ip>/api/ha/config \
  -H "Authorization: Bearer <device-token>" -H 'Content-Type: application/json' \
  -d '{"url":"http://homeassistant.local:8123","token":"<ha-token>"}'
# {"url":"http://homeassistant.local:8123","configured":true,"hasToken":true}
```

It writes the same NVS keys as `CYDHA`; the token is never returned or logged. `GET /api/ha/config`
(or `ha_config_get`) reports `hasToken` only.

Never paste real credentials into a shell you record, a commit, or an agent prompt. The repository
only ever contains `<ssid>`, `<ha-token>`, `<device-token>`.

## Host module tests

```sh
npm run fw:test
```

The tests compile the real firmware sources with `clang` and tiny host stubs for the ESP-IDF /
FreeRTOS calls they touch (`tests/stubs/`). No ESP-IDF tree, no board:

- bounded JSON parse/write (`json.c`) — escapes, truncation, saturated ints, malformed containers;
- screen-model validation and limits (`model_json.c`) — 8 rows, title/label/value caps, id slugs,
  duplicate ids, unknown fields, bytes over 3072, round-trip write, the `theme` field/presets, and
  the device-owned message `ts` timestamp rule (stamp on change, preserve on no-op/offline restore);
- event history (`events.c`, `event_log.c`) — ring fallback order/wrap/`dropped`, the durable
  journal (record encode/decode, wall-clock `at`, `since`, reboot replay, pagination across a full
  64-record history, compaction on the 65th event), `events_get` JSON and `afterSeq` filtering;
- argument / provision-line lookups (`args.c`) — string/int/bool/number lookups, missing keys,
  malformed bodies;
- the **two-slot store** (`screen_store.c`) — slot selection, inactive-slot write, pointer commit,
  legacy migration helpers, and the 0.2.7 content classification / write policy (`screen_store_logic.h`:
  structural → write-through, value-only → 1 s coalesced flush) with a burst write-count check;
- **HA parsing and validation** (`ha.c`) — state/attribute extraction, the fixed attribute subset,
  the fixed scene/entity-line parsers (cap, truncation, pipes in names), the per-domain template
  bodies and their bounded parser, `[a-z0-9_]`/`[a-z0-9_.]` validation, URL/token problems and the
  non-blocking tap queue;
- **Entity-row rules** (`entity.c`) — the 12-domain whitelist and prefix inference, the fixed
  action → HA-service table for every domain, state tone, number stepping and service bodies;
- **Timer row** (`timer`, `model.c`/`model_json.c`) — parse/validate/write, the RAM-only
  Start/Pause/Reset/completion state machine, `changed` reporting, the `screen_set` no-op rule and
  the label-only `row_update` guard;
- **Clock row** (`clock`) — parse defaults (`showDate` true, label optional), validation, writer
  round-trip and equality;
- **Action rows** (`action`) — the `ha_event` kind: event charset, string-only `data`, rejected
  HA-service fields, writer round-trip;
- **Display policy** (`display_policy_logic.h`) — `HH:MM` parsing/formatting, local minute with a
  fixed offset, quiet-window wrap, theme override and brightness (prompt/awake) rules;
- **UI logic** (`ui_logic.h`) — climate clamping/stepping, modal geometry, scene slots, message
  lines, UTC/short-date/HH:MM/footer-date-time/countdown formatters and the status signatures;
- **Scheduled alerts** (`test_events.c`) — invisible until `at`, dismissal before/after, expiry,
  and the deferred journal flush (`cyd_events_flush`);
- **MCP dispatcher** (`mcp.c`) — `initialize`, a 21-tool streamed `tools/list`, the
  self-describing screen/options schemas (including the `theme` enum), `tools/call` wrapping and
  `-32601`;
- **HTTP helpers** (`httpd_helpers.h`) — constant-time compare, MCP brightness mirror;
- **status/LED/heap/WiFi helpers** (`status.h`, `wifi.h`) — the semantic LED mapping, heap-guard
  thresholds and the WiFi backoff curve;
- **sim fixtures** (`sim/test_fixtures.c`) — the fixture documents parse into the model.

These are the modules where a bug is invisible on hardware until it corrupts state.

## Simulator

```sh
npm run sim          # render fixtures to PNGs
npm run sim:check    # render and pixel-diff against sim/reference/
```

`sim/build.sh` compiles the firmware's own model and UI code against LVGL 9.6.0 on the host and
`sim/render.mjs` writes PNGs with no npm dependency. CI runs `sim:check` on every push. There are 27
fixtures: the dashboard rows, the three themes (slate, paper, contrast), the ask/alert/status sheets,
the climate sheet, the message detail sheet, the entity-row screen plus its light, select and
number sheets, the timer row and sheet, the clock screen (with a fixed `epoch`), and the
`footer-stress` screen (long title + offline + alert + footer date-time). A visual change
updates the fixtures/references deliberately; a diff is a regression, not
noise. The panel remains the final visual authority, and `GET /debug/screen.ppm` (development build)
still shows the real framebuffer.

## Development debug endpoints (`/debug/*`)

Release images register **no** `/debug/*` routes. `firmware/main/Kconfig.projbuild` defines
`CYD_ENABLE_DEBUG_ENDPOINTS` (default `n`), and `firmware/sdkconfig.defaults` pins
`CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=n`. That switch compiles out `GET /debug/screen.ppm` and
`POST /debug/click` entirely — handlers, bearer gates and route entries.

To enable them for a local development build only:

- put `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=y` in a **local, uncommitted** `sdkconfig.defaults` (or
  `sdkconfig.dev` used as `SDKCONFIG_DEFAULTS`), or run `idf.py -C firmware menuconfig` →
  **cyd4agents** → *Enable development capture endpoints* and build with that generated `sdkconfig`;
- `scripts/fw-build.sh` deletes `sdkconfig` and regenerates it from `sdkconfig.defaults` on every
  build, so an ad-hoc `sdkconfig` edit alone is discarded;
- keep the release default `n` in the committed tree. `/debug/click` can answer a pending `ask`,
  which defeats the human-consent boundary, and `/debug/screen.ppm` exposes the whole screen.

## Test MCP over the LAN

From any machine on the same network:

```sh
# 1. The server is alive and the token gate works
curl -i http://<ip>/health
curl -i http://<ip>/api/device                      # 401
curl -s http://<ip>/api/device -H "Authorization: Bearer <device-token>"

# 2. A real MCP client
npx -y mcp-remote http://<ip>/mcp --header "Authorization: Bearer <device-token>"

# 3. Or scripted JSON-RPC
curl -s -X POST http://<ip>/mcp \
  -H "Authorization: Bearer <device-token>" -H 'Content-Type: application/json' \
  -d '{"jsonrpc":"2.0","id":1,"method":"tools/list"}'
```

`GET /mcp` answers `405` on purpose; a client that needs SSE is not supported (D03). For `ask`, set
the client HTTP timeout to **≥30 s** — the response is a normal POST body held for up to 25 s.

## CI

`.github/workflows/ci.yml` runs the fast jobs on every push/PR, and keeps the firmware build in a
**separate, clearly-marked job** that needs Docker and network. That job is **manual**: it is gated
on `workflow_dispatch`, so it runs only when triggered by hand (or wired to a release) and never as
part of a push/PR run.

| Job | Command | Runs | Needs |
|---|---|---|---|
| `host-tests` | `npm run fw:test` (clang) | every push/PR | clang only |
| `simulator` | `npm run sim:check` | every push/PR | clang + curl (fetches LVGL at the pinned tag) |
| `secrets` | `npm run check:secrets` | every push/PR | `git`/`grep` only |
| `docs` | `npm run check:docs` | every push/PR | `python3` only |
| `firmware-build` | `npm run fw:build` in `espressif/idf:release-v6.2` | **`workflow_dispatch` only** | Docker + network |

The docs job exists because this repository is mostly documentation: a broken link, a missing anchor
or an unindexed decision file is a real defect here, not a nicety. The fast jobs must not depend on
the firmware-build job.

## Adding a firmware module

1. Put pure logic (parsing, state machines, request building) in a file that compiles without
   ESP-IDF, and add a host test in the same commit.
2. Keep buffers bounded; no allocation in the model or JSON path. The transport may take one checked
   per-request buffer (D13), but it must always be freed and its bound must be a documented constant.
3. If it touches display, touch, WiFi, storage or the HTTP surface, re-read
   [`INVARIANTS.md`](INVARIANTS.md) and the relevant section of [`ARCHITECTURE.md`](ARCHITECTURE.md).
4. Update [`MCP-API.md`](MCP-API.md) and the tests in the same change if the contract moves.

## Troubleshooting the toolchain

[`DEBUGGING.md`](DEBUGGING.md) has the build entries: truncated files on a bind mount, ignored
`sdkconfig.defaults`, stale `build/` after an IDF minor bump, and a locked-down container failing at
component resolution. Those four cover almost every “the build is broken” report.
</content>
