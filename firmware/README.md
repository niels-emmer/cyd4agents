# cyd4agents firmware

The CYD (ESP32-2432S028R) is the whole product: it renders a declarative screen, serves agents over
MCP + REST, answers questions with a tap, and talks to Home Assistant on the LAN. Nothing runs on a
host at runtime.

## Build and flash

The toolchain is pinned to `espressif/idf:release-v6.2` and runs in Docker; the build happens in a
named volume (Docker on macOS truncates parallel writes on bind mounts). Flashing runs natively
because Docker cannot see `/dev/cu.*`.

```sh
npm run fw:build                 # firmware/build/cyd4agents.bin
npm run fw:flash                 # first /dev/cu.usbserial-*
sh scripts/fw-flash.sh /dev/cu.usbserial-2014310
```

Board: ESP32-WROOM-32, 4 MB flash, no PSRAM, ILI9341-class 320x240 panel on SPI2, XPT2046 touch on
SPI3, RGB LED on GPIO 4/16/17. Partition layout: 2.0 MB factory app + ~1.94 MB SPIFFS
(`partitions.csv`). No OTA.

**Panel init matters.** The IDF ILI9341 default VCOM/gamma table leaves this panel visibly washed
out (dark theme renders as grey). `display.c` overrides it with the CYD/Adafruit power, VCOM and
gamma sequence; do not remove it. Full write-up: [`docs/DISPLAY-HARDWARE.md`](../docs/DISPLAY-HARDWARE.md).

## Provisioning (serial, 115200)

The console and provisioning share UART0. The one-line JSON form is what the browser flasher's setup
form sends (`docs/flasher/setup.js` over Web Serial); the older space-separated lines still work
unchanged.

```
CYDPROV {"ssid":"My Home Net","password":"pa ss word","ha_url":"http://homeassistant.local:8123","ha_token":"<long-lived-token>","device_token":"<16..64 hex>"}
CYDWIFI <ssid> <password>            # legacy: no spaces allowed in either value
CYDHA <base-url> <long-lived-token>
CYDTOKEN <device-api-token>
```

`CYDPROV` takes any subset of `ssid`, `password`, `ha_url`, `ha_token` and `device_token` — at least
one, and `ssid`/`password` must come together. Limits: SSID ≤ 32, password ≤ 64, `ha_url` ≤ 96 (plain
HTTP only), `ha_token` ≤ 512, `device_token` 16–64 hex characters. It stores each value through the
same NVS path as the legacy lines, prints a non-secret acknowledgement and reboots so the caller can
read the whole boot log:

```
I (1234) provision: provisioned wifi=1 ha=1 token=1
```

A rejected document prints the reason and stores nothing, e.g. `CYDPROV rejected: https is not
supported; use the LAN plain-HTTP endpoint`. `CYDRESTART` reboots the device on demand. The line
buffer is 1024 bytes; a longer line, or one containing a control byte, is discarded whole rather than
parsed in part.

`CYDHA`/`ha_url` must be plain HTTP on the LAN (`curl -i http://<ha>:8123/api/` should return 401).
On first boot the firmware generates the device API token and prints it once on the console; set your
own with `CYDTOKEN` or `device_token` if you prefer. Neither the SSID, the passphrase nor any token is
ever logged — only lengths and `0/1` acknowledgements.

Boot prints `joined "<ssid>" ip=<ip> http://<ip>/mcp`.

## Surfaces

- `POST /mcp` — JSON-RPC 2.0 (stateless), protocol `2025-06-18`, **21 tools**: `screen_get`,
  `screen_set`, `screen_edit`, `row_update`, `alert`, `dismiss`, `ask`, `wait_for_answer`, `cancel_prompt`,
  `events_get`, `presence`, `ha_states`, `ha_call`, `ha_scenes`, `ha_entities`, `ha_config_get`,
  `ha_config_set`, `device_status`, `set_brightness`, `display_config`, `help`. `tools/list` carries
  a description and input schema for each.
- REST mirror — `/api/screen`, `/api/screen/edit`, `/api/screen/row/{id}`, `/api/events`,
  `/api/events/wait`, `/api/alert`, `/api/ask`, `/api/presence`, `/api/ha/states`,
  `/api/ha/call`, `/api/ha/config`, `/api/ha/entities`, `/api/scenes`, `/api/display`,
  `/api/device`, `/api/brightness`. Everything except the three public routes needs
  `Authorization: Bearer <token>`.
- Public — `GET /health` (liveness: `{ok,uptime}` only), `GET /` (landing page),
  `GET /.well-known/mcp.json` (discovery).
- `ha_config_get`/`ha_config_set` (or `GET`/`POST /api/ha/config`) configure Home Assistant at
  runtime; the token is write-only and never returned.

A screen document is `{title, theme?, rows[]}` with up to 8 rows of `status`, `action` (kinds
`ha`, `ha_scene`, `ha_event`, `event`, `none`), `toggle`, `stepper`, `divider`, `climate`,
`multi_status`, `scene_bar`, `message`, `entity`, `timer` and `clock`. See `docs/MCP-API.md` for the
full schema. `help` (in `tools/list`) describes every row and action from the device itself.

## Persistence

The screen is cached in **two SPIFFS slots** (`/spiffs/screen.0`, `/spiffs/screen.1`) with the active
slot named by an NVS pointer. A save writes the inactive slot, reads it back, then commits the
pointer; a torn write leaves the previous screen intact. A legacy single-file cache is migrated once.
The newest 64 events persist in a SPIFFS **journal** (`/spiffs/events.log`; appends are flushed from
the 500 ms housekeeping tick, replayed at boot, `seq` continues across reboot). Backlight brightness
and the display policy (quiet hours, fixed UTC offset, day/night theme schedule) are persisted in
NVS and restored at boot.

## What the panel shows

- **Welcome** (compiled default): a welcome message and an **OK** button. Tapping OK shows the ready
  screen with the device IP; the tap is recorded in the durable event history.
- An agent-pushed screen is cached in SPIFFS and restored at boot before the network starts.
- Alerts render as a banner; `ask` renders a modal with one row per option (up to 4).
- The footer (status strip) shows the connection dot, the local date-time
  (`dd-mmm-yy hh:mm am/pm`), the screen title, and the WiFi/HA/alert/presence cluster; tapping the
  cluster opens the status sheet. The title bar is opt-in (`CYD_UI_TITLE_BAR=1` in `include/ui.h`).

## Notes

- The display's horizontal mirror is corrected in the flush callback because MADCTL is inert on this
  panel; touch needs no mirror (calibration min/max are the authority).
- Heap after WiFi + HTTP + LVGL is ~85-100 KB free on this unit (measured ~94 KB / 86 KB largest
  block on the reference unit after the M14 flash); every response/body buffer is bounded and the
  model allocates nothing after init.
- The API token lives only in NVS. Never put WiFi/HA tokens in a screen document or the repo.
- **Development builds only:** `GET /debug/screen.ppm` (bearer token) streams a full 320x240 PPM of
  the LVGL framebuffer using a flush hook; no full framebuffer is allocated. `POST /debug/click
  {"id":"ok"}` replays a row action from the LVGL task. Both are compiled out unless
  `CONFIG_CYD_ENABLE_DEBUG_ENDPOINTS=y` (default `n`; see `docs/DEVELOPMENT.md`), because
  `/debug/click` can answer a pending `ask`. A release image has no `/debug/*` route.
