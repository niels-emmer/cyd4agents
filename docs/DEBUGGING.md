# Debugging

Field manual. Symptom → likely cause → what to do. Ordered roughly by how often each one wastes an
hour.

Most hardware entries below were established on the prior `cyd-macropad` project on the same board and
still apply here; the display and tap-reboot entries are **from this firmware's own bring-up**. The
server entries (MCP, HA, DRAM, prompts) describe the built v1. The panel-specific write-up, including
the PPM capture workflow, is [`DISPLAY-HARDWARE.md`](DISPLAY-HARDWARE.md).

## First, get the logs

| Want | Do |
|---|---|
| Device serial log | `screen /dev/cu.usbserial-* 115200` — one process only, and the CH340 control lines must be asserted (below) |
| Liveness | `curl -s http://<ip>/health` (`{ok,uptime}`; heap is in `/api/device`) |
| HA health, revision, pending prompt | `curl -s http://<ip>/api/device -H "Authorization: Bearer <device-token>"` |
| What the device holds on screen | `curl -s http://<ip>/api/screen -H "Authorization: Bearer <device-token>"` |
| Serial heartbeat (every ~6 s) | `alive uptime=… heap=… free_block=… wifi=<ip>\|down ha=up\|down rev=…` on the console |
| What the panel actually shows | `curl -s -o /tmp/cyd.ppm http://<ip>/debug/screen.ppm -H "Authorization: Bearer <device-token>"` (P6 320×240; **dev build only**) |
| Replay a tap without touching the glass | `curl -s -X POST http://<ip>/debug/click -H "Authorization: Bearer <device-token>" -H 'Content-Type: application/json' -d '{"id":"ok"}'` (**dev build only**) |
| Answer a pending prompt without touching the glass | `curl -s -X POST http://<ip>/debug/click … -d '{"id":"<option-id>"}'` (**dev build only**; this is why it is not in a release image) |
| Open or close the device status sheet | `curl -s -X POST http://<ip>/debug/click … -d '{"id":"status"}'` (**dev build only**) |
| Open a message detail sheet / close it | `… -d '{"id":"<message-row-id>"}'` then `… -d '{"id":"message-close"}'` (**dev build only**) |
| Why a request failed | the response body (`400` names the field; `401` means the token; `405` means the wrong method) |

Only one process may hold the serial port. A stray `screen` session is the most common cause of
“device not found”. The device logs at boot and then heartbeats; if you attach after boot, wait for a
heartbeat rather than concluding the board is dead.

## A message sheet shows sender but no timestamp

*Cause:* the device clock is not synchronised yet. The board has no RTC; `time/clock.c` starts SNTP
(`pool.ntp.org`, UDP 123) once WiFi has an IP (from the heartbeat's `refresh_status()`), and `cyd_clock_epoch()` reports 0 until
the reply arrives (the serial log prints `sntp started (pool.ntp.org)` and then
`wall clock synced epoch=…`). An offline board, an unprovisioned board, blocked outbound UDP/DNS,
or a note set before the first sync shows sender and full text with no timestamp. Rows restored with
`ts` keep it across reboot; an old row with `ts` absent is stamped when its text changes.

## The device is silent (no serial output at all)

Four traps produce identical silence. Check in this order — each was hit for real on the same board.

1. **The CH340 control lines are inverted.** `DTR` and `RTS` must both be **asserted** for the board
   to run. Both deasserted holds EN low and the UART stays mute. Pulse one low and back to reset.
   Measured sweep:

   ```
   {dtr:false, rts:false} -> 0 bytes       {dtr:true, rts:false} -> 0 bytes
   {dtr:false, rts:true } -> 0 bytes       {dtr:true, rts:true } -> logs
   ```

2. **`/dev/tty.*` closes on carrier loss.** Use the `cu` sibling (`/dev/cu.usbserial-*`) for a
   long-lived connection; the `tty` path is what enumeration reports, not what you should open.
3. **Opening the port reboots the board.** Anything sent in the first ~2.5 s — including a
   provisioning line — is lost. A single attempt always fails; retry after the boot log settles.
4. **Nothing new after boot.** The firmware logs at boot and heartbeats every ~6 s. Attach and wait
   one heartbeat interval (`screen … --seconds 12` equivalent) before replacing hardware.

## The device does not appear on serial

1. **Cable.** Charge-only USB cables are common. The CH340 must enumerate: `ls /dev/cu.usbserial-*`.
2. **Port held by another process** (`screen`, a previous flash, the browser installer tab).
3. **Autodetect found nothing** — the CH340 is VID/PID `1a86:7523`.
4. **Dual-USB board, USB-C→USB-C cable** does not power it (no CC resistors). Use USB-A→USB-C.
5. **Docker cannot pass USB through on macOS.** Expected, not a bug: build in the container, flash
   on the host.

## Display initialises then hangs

*Cause:* display and touch sharing one SPI bus.

The ILI9341 is on HSPI (CLK 14, MOSI 13, MISO 12) and the XPT2046 on VSPI (CLK 25, MOSI 32, MISO 39).
Initialising the touch controller on the display's bus hangs the display mid-init and looks exactly
like a dead board. Two `spi_bus_config_t` instances, two `spi_bus_initialize` calls. See I1 and the
[hardware map](ARCHITECTURE.md#hardware).

## Image fills about three quarters of the width, with a band of noise

*Cause:* the framebuffer width disagrees with the glass. This panel addresses **320 columns**; LVGL
configured for 240 leaves 80 px of every row unwritten and showing stale GRAM. 240/320 is exactly the
three-quarters that remains.

*Fix:* configure panel and LVGL as landscape **320×240**. Do not reach for MADCTL first — the next
entry explains why it will cost you an evening.

## The image is mirrored, and MADCTL changes do nothing

Measured on this panel: a raw `0x36` sweep through `0x48, 0x08, 0x28, 0x00, 0xE8` produced **no
visible change**, and `esp_lcd_panel_mirror(true, false)` did nothing either. The LVGL port's
`rotation.mirror_x` is not a pixel transform — it forwards to that same inert register.

The flip is therefore done in software: `mirror_flush()` in `firmware/main/display/display.c`
reverses each row and remaps the flushed area's x-range (`x1' = W-1-x2`, `x2' = W-1-x1`).
Row-reversal alone is correct only for full-width bands; the x-remap is what makes sub-rectangle
flushes land correctly. See D10 in the prior project and I1 here.

**Colour order is a separate bit that does work:** with BGR the red marker rendered blue, so the
panel wants **RGB**.

## Deciding orientation without guessing

Draw two asymmetric markers — a red bar on the left edge, a green bar across the top — and ask the
human what they see. Every wrong hypothesis (mirrored, rotated, band) is distinguishable from one
sentence, which is far cheaper than a register sweep. Remove the markers once orientation is settled.

## White or blank screen

*Cause:* panel controller mismatch, backlight off, or a buffer that never got flushed.

1. **Board variant.** Original micro-USB boards use **ILI9341**. Dual-USB CYD2USB boards ship
   **ST7789 or ILI9342**, inverted; the wrong panel init leaves the glass white while the device is
   healthy and logging. Identify by behaviour, not silkscreen.
2. **Backlight is GPIO 21 through `ledc`.** A blank screen with a working panel is usually
   `duty = 0`. The boot restores the persisted percent (100 % when unset); `set_brightness` persists
   the new value, so a reboot should not leave it at zero or unexpectedly bright.
3. **Is the device alive?** If the heartbeat prints and `/health` answers, the bug is in display init
   or flushing, not the network.
4. **`screen_get` still works when the panel is blank.** It tells you the UI model is correct and the
   panel is the problem.

## Dark theme looks washed out (grey, not black)

*Cause:* the panel's default ILI9341 power/VCOM/gamma table. The image is legible and correctly
oriented, but every dark pixel is lifted to mid grey. This is **not** the renderer and **not** a
CYD2USB inversion.

*Proof it is panel init:* a flush-hook capture (`GET /debug/screen.ppm`, dev build) shows the true `#0b0f14`
background and dark rows in the PPM while the glass looks grey.

*Fix:* `display.c` passes the classic CYD/Adafruit vendor init sequence (power B/A, timing, pump,
VCOM `0xC5 3E 28`, `0xC7 86`, positive/negative gamma `0xE0`/`0xE1`) through
`ili9341_vendor_config_t.init_cmds`. Do not lighten the theme; that only looks right on one board.
Full write-up: [`DISPLAY-HARDWARE.md`](DISPLAY-HARDWARE.md).

## Tapping a row reboots the board

*Signature:* the event ring records the tap (`event seq=… row=ok kind=tap`) but no `screen set` line
follows, and the next log line is a fresh boot.

*Cause:* tap handlers run on the LVGL task and build a `cyd_screen_t` (~2 KB) on its stack. With the
old 6 KB task stack that local plus LVGL's event/render call depth overflowed. The stack is now
**10 KB** (`port_config.task_stack` in `display.c`).

*Reproduce without a human tap:* `POST /debug/click {"id":"ok"}` (dev build) replays the row action from the LVGL
task. If it reboots there, it is the stack, not touch. If you add a large local to a tap handler,
raise the stack rather than moving the data to a global.

## GPIO36 pull-up error in the boot log

`E gpio: gpio_pullup_en(89): GPIO number error (input-only pad has no internal PU)` — GPIO36 is
input-only. Set `pull_up_en = GPIO_PULLUP_DISABLE` for the touch IRQ; the XPT2046 module pulls it up
externally. Harmless, but it hides real GPIO problems in the log.

## Touch lands in the wrong place

*Cause:* stale calibration, a wrong axis transform, or hit boxes computed from a different rotation
than the one drawn.

Every touch logs one line at INFO, which is the fastest answer available:

```
I (1234) touch: down raw=(3100,1900) -> (285,120)
```

`raw` is what the XPT2046 returned; the pair after the arrow is the logical coordinate LVGL was
given. Tap the four corners and read the four pairs — the mapping is confirmed or refuted in one tap
per corner.

1. **Mirrored (press right, left fires).** The display flip is applied to pixels in `display.c`, so
   logical x already *is* physical x; any flip in `touch.c` mirrors every press. This was a real
   defect on the prior board, found on hardware, not by a test.
2. **Compressed to one side or dead at an edge.** The calibration ranges are wrong for this board:
   `XPT_RAW_X_MIN/MAX` and `Y_MIN/MAX` in `main/touch/touch.c` are the authority for axis direction.
   A film that really is reversed needs its min/max swapped, not another flip. Never copy another
   board's numbers.
3. **Offset by a constant.** Usually the panel's active area under the bezel; measure the ranges from
   the `down raw=` line.
4. **Boxes right, touch wrong** is the mapping above; **boxes wrong** is layout maths in `ui/rows.c`.

## Touch sticks, double-fires, or drops taps

*Cause:* IRQ handling and threshold. The XPT2046 fires cheap interrupts; polling IRQ without debounce
produces double taps, and too low a threshold produces ghost presses on release. Tune `threshold`,
debounce in firmware, and keep tap/long-press timing in one place.

## WiFi never connects

1. **2.4 GHz only.** The ESP32 has no 5 GHz radio; a 5 GHz-only SSID simply never appears.
2. **WPA3-only networks fail.** Use WPA2 or mixed mode, or a dedicated IoT SSID.
3. **Channels 12–13** need the correct country code in `sdkconfig`; otherwise association fails with
   no useful log line.
4. **AP/client isolation** on guest networks blocks the device from HA and the agent even though it
   is associated.
5. **Credentials are provisioned over serial** (`CYDPROV {"ssid","password"}` or the legacy
   `CYDWIFI <ssid> <password>` → NVS). Re-provisioning is the fix for a typo; there is no captive
   portal to fall back on (D08).
6. **Did the `CYDPROV` line land whole?** The buffer is 1024 bytes and an over-long or control-byte
   line is discarded with `serial line discarded (too long or not printable)`; a rejected document
   prints `CYDPROV rejected: <reason>` and stores nothing. Silence on both means the bytes never
   arrived — the port was opened in the first ~2.5 s and reset the board.

## Device connects, then drops

*Cause:* the DHCP lease moved, or the AP dropped the client.

There is **no mDNS** (D08), so there is nothing to go stale. The device announces the DHCP hostname
`cyd4agents` (option 12), so the router lease usually shows that name and, where the router registers
leases in local DNS, `cyd4agents.lan` resolves. If the name does not resolve, read the address the
device prints — `joined "<ssid>" ip=… http://…/mcp` on the console, `wifi=<ip>` in the heartbeat — and
use that; the IP is always the fallback. A changed lease is the most common cause of “the device went
away”, so reserve MAC `78:1c:3c:2c:62:e4`. If the IP is stable and requests still fail, check the token
(`401`) before suspecting the radio.

## Out of DRAM / boot fails with `dram0_0_seg overflowed`

*Cause:* no PSRAM. Every static buffer competes for ~320 KB of DRAM, and the server's 4 KB + 4 KB +
2 KB + model + ring is a deliberate trade against the ~27 KB freed by deleting the host protocol.

*What to read:* the boot line and the serial heartbeat (logged about every 6 s).

```
I (812) cyd: alive uptime=12s heap=41200 free_block=24576 wifi=192.168.1.50 ha=down rev=3
```

- `heap` trending down over minutes is a leak. The HTTP/MCP layer allocates bounded per-request
  buffers and frees them; anything that is not freed (or any allocation in the model path) is a bug.
- `free_block` much smaller than `heap` means fragmentation. The transport streams replies and a tool
  call needs only its 4 KB result, so a 7 KB block is workable; the old 16 KB response buffer was the
  thing that failed first (D13, AUDIT.md).
- `dram0_0_seg overflowed by N bytes` at link time means a static addition does not fit.

*What to do:* measure before changing. The ordered fallbacks are: reduce rows from 8 to 6, slow the
HA poll (5 s → 10 s), drop the HA scenes cache, or move to the ESP32-S3 (PSRAM) variant. Never “fix”
it by making a buffer dynamic or by removing the bearer gate. The heap guard must fail one request
gracefully (`503`/`-32603`) rather than panic.

## A heavy request returns `503 "insufficient memory (heap guard)"`

*Cause:* the heap guard refused a heavy operation because free heap (`< 12 KB`) or the largest free
block (`< 6 KB`) fell below its floor. That is the guard working: it turns a would-be allocation panic
into a structured error. `screen_set`, `screen_edit`, `row_update`, the HA tools and (in a dev build)
`/debug/screen.ppm` are gated; reads (`/health`, `/api/device`, `screen_get`, `events_get`,
`ha_config_get`, `help`) are not.

*What to do:* check `heap`/`freeBlock` in `/api/device` or the heartbeat. A low `freeBlock` with a
healthy `heap` is fragmentation — often another large response in flight. Reduce the request (fewer
rows), retry, or reboot if it persists. Do not raise `RESP_MAX` or remove the guard to "fix" it; a
blanket 503 under genuine pressure is correct. The LED turns red while the level is critical.

## `ha_scenes` returns `503` or a short list

`ha_scenes` lists every scene through one fixed `POST /api/template` (D15). `503 "not configured"`
means no HA; `503 "unreachable or returned an invalid response"` means the template call failed (HA
down, non-2xx, timeout). A short list is expected at the 48-scene cap or when HA names are cut off by
the 4 KB capture — an incomplete line is skipped, never guessed. It is not the polling path: a working
`sensor` read does not guarantee this endpoint; check HA's `/api/template` reachability.

## The theme did not change

`theme` is applied by `screen_set` and persisted with the screen; it is a preset name
(`slate`/`paper`/`contrast`), not a colour. `row_update` cannot change it — re-post the screen with the
theme. Verify with `screen_get` (the `theme` field) and `GET /debug/screen.ppm` per preset (dev
build; a release image has no `/debug/*`). An unknown
theme is a `400`, not a silent default; a document with no `theme` is `slate`.

## Offline or unknown values show `-` (not an em dash)

The UI renders an ASCII hyphen `-` for an offline bound row or an unknown value. The baked Montserrat
fonts carry no em dash `—`, and adding a glyph costs flash; this is a documented M10 deviation, not a
rendering bug. Do not "fix" it by widening the font range without a deliberate size check.


## Home Assistant is unreachable

Check in this order; each has a distinct signature.

1. **Base URL.** `CYDHA` (or `ha_config_set` / `POST /api/ha/config`) must be `http://<host>:8123`
   (no trailing slash). `curl -i http://<ha-host>:8123/api/` from a laptop on the same LAN must return
   **401** — that proves the host is right and only auth is missing. An `https://` URL is rejected
   with a `400` naming TLS as unsupported.
2. **TLS.** The device cannot do a TLS client handshake (~40 KB heap). If HA is HTTPS-only
   internally, M5 is blocked; do not add a “skip verify” flag, and do not switch the whole design to
   agent-side HA (D04).
3. **Token.** A wrong or revoked long-lived token returns **401** from HA. `device_status.ha` is
   `false`; the row shows `-`. Re-provision `CYDHA <url> <ha-token>`, or call `ha_config_set` with the
   new token (the response never echoes it).
4. **`device_status.ha` is `false` and `ha_states` returns `503 "home assistant is not configured"`**
   — no `CYDHA` line or `ha_config_set` call has been made. Provision it.
5. **Reaching HA but every entity is `unavailable`** — an HA-side problem, not the device: check the
   entity id and that the integration is loaded.
6. **`ha_call` returns `400` / `isError` for a valid-looking entity** — `domain`/`service` must match
   `[a-z0-9_]+` and `entity_id` `[a-z0-9_.]+`; a hyphen or space is rejected before the request.

A failed poll marks HA down and backs off; recovery is automatic. The row must never block the LVGL
task while HA is slow (I11). Taps are dispatched asynchronously for the same reason (I16): if a tap
makes the panel freeze while HA is slow, check that the handler uses `cyd_ha_call_async()` and not
the blocking `cyd_ha_call()`.

## Boot reboots in a loop right after `ui: renderer ready`

*Cause:* the compiled welcome/ready screen copied the current theme by snapshotting a whole
`cyd_screen_t` **in addition to** the screen it was building, so two ~2 KB structs sat on the
6144-byte **main** task at boot and overflowed it (F15). The log shows `ui: renderer ready`, then no
`restored`/`welcome` completion and a fresh boot.

*Fix:* read only the theme with `cyd_model_theme()` instead of a second snapshot. Any new code that
needs one field of the model should add a small accessor, not copy the whole struct onto a small task.

## Boot loops on a board with no stored credentials (or none yet written)

*Symptom:* logo → the last cached screen → a white flash → logo again, roughly every 2.6 s, on a
**fresh or NVS-erased** board, and while the browser flasher is still writing config. The image is
flashed and healthy; it only loops while there is nothing in NVS.

*Cause (F17):* `esp_netif_init()` and the default event loop lived **inside `cyd_wifi_start()`, after
the credential check**. With no credentials the station returned early, so lwIP never existed, and
`cyd_httpd_start()` still started the server, whose first act is `socket()`. lwIP then asserted in
`tcpip_send_msg_wait_sem` ("invalid mbox") → `abort()` → `SW_CPU_RESET`. Not a brownout and not a
stack overflow: the console says so plainly.

```
W (1528) wifi: no credentials in NVS
assert failed: tcpip_send_msg_wait_sem /IDF/components/lwip/lwip/src/api/tcpip.c:454 (Invalid mbox)
Backtrace: … httpd_server_init … cyd_httpd_start … app_main …
rst:0xc (SW_CPU_RESET)
```

The `rst:` line is the diagnosis: `0xc (SW_CPU_RESET)` with an `assert failed:` above it is a code
fault; `0xf (RTCWDT_BROWN_OUT_RESET)` would be power (see the supply note below). Catch it by pulsing
**RTS only** (EN), leaving DTR deasserted so IO0 stays high — a DTR pulse lands the board in ROM
download mode instead. Opening the port already reboots it, but that loses the ROM banner.

*Fix:* the stack is initialised unconditionally and once (`cyd_net_init()` in `net/wifi.c`, called
from `app_main()` before the station and the server, and idempotently from `cyd_wifi_start()`);
`cyd_httpd_start()` refuses with a logged error rather than opening a socket on an uninitialised
stack (I15); the HA poller starts only when the station did. An unprovisioned board now boots to the
cached screen (or the compiled welcome screen on a blank SPIFFS) and stays up.

*If it really is a brownout* (`0xf RTCWDT_BROWN_OUT_RESET`, sometimes with `Brownout detector was
triggered`): that is supply, not firmware. These boards pull peaks while the radio associates and
while the panel flushes; a USB port that also powers the flasher can sag. Use a powered 5 V/2 A
supply and a short cable before touching code. Lowering `esp_wifi_set_max_tx_power()` masks it on one
board and hides a bad supply on every other.

## `/debug/screen.ppm` reboots on a multi-row or stepper screen (dev build)

*Cause:* `cyd_capture_stream` calls `lv_refr_now()` to render a whole frame. It ran on the 6144-byte
`esp_http_server` worker, and a 5-row/stepper screen needed the same depth the 10 KB LVGL task uses,
so the worker stack overflowed and corrupted the scheduler (F15) — the captured PPM is truncated.

*Fix:* the PPM capture runs on its own 14 KB task (`http_ppm`), and the worker returns immediately;
a concurrent capture is a clean `503`. Do not move `lv_refr_now()` back onto the HTTP worker.

## The board reboots or panics on the first HA call

*Cause (F14):* before 2026-12-06 the HA HTTP client ran on the 6144-byte `esp_http_server` worker.
`cyd_ha_states_json` kept a ~3.8 KB `cyd_screen_t` on that stack and `esp_http_client` added its own,
so the stack overflowed into heap and corrupted a FreeRTOS ready-list owner pointer. The next context
switch then raised `LoadProhibited` in `prvSelectHighestPriorityTaskSMP` with a corrupted backtrace —
it looks like a crash deep in FreeRTOS, not in HA code. `EXCVADDR` was a small garbage pointer such as
`0x00b83fc4`, and the device rebooted.

*Fix, and what to check if it recurs:* all HA I/O runs on the dedicated 8 KB `ha_http` task
(`firmware/main/net/ha.c`); never call `esp_http_client_*` from an HTTP handler or the LVGL task. A
tap only copies its service call onto that worker's queue (`cyd_ha_call_async()`, D17/I16). The
response body is captured through `HTTP_EVENT_ON_DATA` — `esp_http_client_perform()` reads and
discards the body, so `esp_http_client_read_response()` after `perform` always returns 0. Treat `null`
HA attributes (e.g. `brightness` on an off light) as absent. Any HA failure must return a structured
`503` with `device_status.ha` false; a panic here is a device bug, not an HA problem.

## Bound rows show `-` and a red tone

*Cause:* the poll for that entity failed (HA down, wrong entity id, or a response larger than the
2 KB buffer). Check `device_status.ha` first; if it is `true`, the entity id in the screen is wrong or
the entity is `unavailable`. Re-post the screen with the right `entity`. Bound rows render the
entity's `state` string; `ha_states` additionally returns a fixed attribute subset, but the poller
does not render attributes.

## An MCP client refuses the plain-HTTP remote

*Symptom:* the client errors at connect, or insists on `https://`.

*Cause:* many desktop MCP clients require TLS for a remote server. The device deliberately has none
(D07).

*Action:* bridge on the **agent side**, not on the device:

```sh
npx -y mcp-remote http://<ip>/mcp --header "Authorization: Bearer <device-token>"
```

Do not add TLS to the firmware, and do not expose the device through a public tunnel.

## A screen POST returns 501, or a large `screen_set` from an agent fails

*Cause:* the client framed the body with `Transfer-Encoding: chunked`. esp_http_server has no chunk
decoder and rejects **any** chunked request with `501` ("Transfer-Encoding is not supported" in
`httpd_parse.c`) — this is a protocol refusal, not the 4 KB body buffer. Some clients switch to
chunked above roughly 975 bytes, so a 1,144-byte `Content-Length` POST succeeds while the same body
sent by such a client fails.

*Action:* make the body measurable (send a string or `Buffer`, which sets `Content-Length`), or use
`screen_edit` — `{title?,theme?,clear?,set?:[row],delete?:[id]}` — and change one small row at a time
(`POST /api/screen/edit` on REST). Do not add a chunk decoder to the transport for one client.

## MCP returns 405

*Cause:* the client is using `GET /mcp` for an SSE stream. This server is stateless POST-only; there
is no SSE (D03). Use a Streamable-HTTP client or `mcp-remote`.

## MCP returns 401 (but `curl /health` works)

*Cause:* the token. `Authorization: Bearer <device-token>` must be on every request; clients sometimes
strip custom headers on redirect or on a second request. Confirm with `curl` and the same header, then
check the client's header configuration. `CYDTOKEN` is stored in NVS; re-provision if it was never
set.

## `tools/list` fails or truncates

*Cause:* since 0.2.2 the listing is streamed straight from the static `TOOLS_JSON`, chunk by chunk,
so it no longer needs a contiguous buffer and cannot fail for want of 16 KB. A truncated listing
means the *client* or an intermediary mangled a chunked response, not the device.

*Action:* confirm with a raw `curl` (`Content-Length` absent, `Transfer-Encoding: chunked` present)
and check the heartbeat for `free_block`. If a tool call itself returns `-32603`, the 4 KB tool-result
allocation failed; that is fragmentation (see above).

## `sim:check` fails after a UI change

*Cause:* the host LVGL render differs from `sim/reference/`. That is the visual gate working.

*Action:* render the fixtures (`npm run sim`), look at the PNGs, and confirm the change was intended.
If it was, replace the affected reference images in the same commit and mention it in the PR. If it
was not, the diff names the regression. Never loosen the pixel tolerance to make a real change pass.

## `ask` times out at 25 s

*Cause:* the per-call window, not a broken prompt.

- The tool returns `{"promptId":7,"timeout":true}` and **the prompt stays on screen for a 10 s grace**.
  Call `wait_for_answer` (another ≤25 s) or `cancel_prompt` within it; with no waiter for 10 s it
  auto-dismisses and appends a `prompt_expired` event.
- If the **client** reports a timeout at ~10–30 s, its HTTP timeout is too short: the response is a
  normal POST body held for up to 25 s. Set the client timeout to **≥30 s**.
- If the prompt never appeared, check the response and `device_status.pendingPrompt`; a `400` means
  the options were invalid (1–4 options, each with `id` and `label`). A replaced prompt returns
  `{"promptId":7,"replaced":true}`.
- A prompt that is never answered auto-cancels after 5 minutes (and 10 s after the last waiter gives
  up); the modal disappearing on its own is expected.
- Every `ask`/`wait_for_answer` (REST or MCP) runs its blocking wait on its own task, so other routes
  stay reachable; only **one** blocking wait may be in flight, and a second gets
  `503 {"error":"another blocking wait is in progress"}`. Capture or tap **after** the call returns —
  a timed-out `ask` leaves the modal up because the prompt stays pending.

## A second `ask` replaced the first

*Cause:* one pending prompt at a time (I4). The first call resolves as replaced and an event is
emitted; the panel shows the second question. This is by design, not a race. Agents that need to
serialise should wait for `wait_for_answer` rather than firing a new `ask`.

## `400` on a screen (oversized or unknown field)

The REST body names the field, e.g. `{"error":"unknown field \"colour\""}`; an MCP tool error puts
`{"error":"...","detail":"..."}` in the text content with `isError:true`.

1. **Request body > 4096 bytes or screen > 3072 bytes** — the detail says which. Reduce rows or text;
   the limits exist because the receive buffer is 4 KB (I3).
2. **Unknown field** — you are sending pixels, colours, coordinates or a typo (`colour`, `x`, `width`,
   `image`). Screens carry values, not presentation (I2).
3. **More than 8 rows**, a too-long `title`/`label`/`value`, or a bad id — the detail names it.
4. **Unknown `tone`** — use `ok`, `warn`, `err` or `muted`.
5. A rejected document changes nothing; the previous screen stays. There is no partial apply.

## Events are missing / `afterSeq` behaves oddly

1. **Journal full.** The durable history keeps the newest 64 events; when it fills, the oldest 32 are
   compacted away and `dropped` counts them. A reply that did not fit the 4 KB buffer says
   `"more":true` and returns `nextSeq` = the last event included: call again with `afterSeq=nextSeq`.
2. **No journal attached.** If SPIFFS failed to mount (`cyd_screen_store_ready()` false) or the file
   is unusable, the device falls back to the 16-entry RAM ring; ring overflow then increments
   `dropped` and the history is lost on reboot. Serial log says
   `event journal replayed: N records, next seq N` at boot when it is attached.
3. **Reboot.** With a journal `seq` continues after the last stored event; the serial log line above
   shows the count replayed. Without one `seq` restarts at 1.
4. **`since` returns nothing.** The filter matches only events with a wall-clock `at` (UTC epoch
   seconds) at or after `since`; events recorded while SNTP was unsynchronised have no `at` and are
   skipped. Check `device_status`/the heartbeat log for `wifi`/time sync, and read unfiltered with
   `afterSeq` to see them.
5. **You read with `after=0`** and got the retained events (up to 64, paged by `more`) — that is the
   whole retained history, not a bug.
6. **A brand-new event is visible but not yet in the journal.** Appends are deferred to the 500 ms
   housekeeping tick (`cyd_events_flush`, D24/I17): `events_get` merges the un-flushed ring, so the
   event reads immediately; a power cut inside that window loses it (at most the last ~500 ms / 16
   events). A burst above 16 events in one tick keeps only the newest 16 in RAM.
7. If `seq` is not increasing at all, taps are not reaching `events.c`; go back to the touch entry.

## The clock row shows `--:--` or the footer has no date-time

1. **No SNTP sync yet.** `device_status` reports `synced` and `time` (0 until the clock is plausible,
   i.e. >= 2024-01-01). The board has no RTC: SNTP starts once WiFi has an IP and can take a few
   seconds after association. Both the clock row and the footer stay blank/`--:--` until then —
   that is the honest placeholder, not a bug.
2. **WiFi down / UDP 123 blocked.** With no network the clock stays unset across a reboot (the
   cached screen still renders). Check `device_status.wifi`.
3. **Time is right but not local.** `tzOffsetMin` is a fixed offset (default 0 = UTC, no DST
   rules). Set it with `display_config {"tzOffsetMin":60}` (CET) and update it for DST; the footer
   and clock row pick it up within the 2 s heartbeat.
4. **Row shows `--:--` only on that row.** A `clock` row is built from the synced clock; if the
   footer shows a time and the row does not, the row is a stale cached document — `screen_get` will
   show its `type`. The footer is not a row and cannot be removed by a screen.

## Quiet hours or the day/night theme do nothing

1. **Clock not synced.** Both need a synchronised wall clock; with `device_status.synced:false`
   nothing changes, whatever the config says.
2. **Config disabled or window invalid.** `GET /api/display` shows the effective policy: `quiet`
   must be `true` with a valid `quietFrom`/`quietTo` (`HH:MM`, distinct, may wrap past midnight),
   and `themeSchedule` must be `true` for the theme swap. Everything defaults off.
3. **Wrong local time.** `quietFrom`/`quietTo` are local `HH:MM` (epoch + `tzOffsetMin`); with an
   offset of 0 the window runs in UTC. Check `device_status.tzOffsetMin`.
4. **Brightness looks unchanged.** A pending `ask` always shows at the user brightness (by design);
   `quietBrightness:0` blanks the backlight but keeps rendering. The 2 s heartbeat applies changes,
   so a window boundary can be up to 2 s late.
5. **You set the brightness during quiet hours.** An explicit `set_brightness` wakes the panel to
   that brightness for the rest of the current quiet window; it is dimmed again at the next window.
6. **Theme reverted by the next `screen_set`?** It should not be: the schedule overrides only the
   rendered preset; `screen_get.theme` stays what the agent set. Check `screen_get` for the
   document's theme and the display for the override.

## A timer resets to its full duration after a reboot

By design (D20): timer runtime state is RAM-only — a reboot returns every timer row to idle at its
configured `seconds`. A scheduled `alert {at}` is likewise forgotten. Completion fires a
non-sticky "Timer done" alert and a `timer_done` event from the 500 ms tick; a control that changes
nothing (start on a running timer, pause on an idle one) emits no event by design. Logs show
`events: event seq=… row=… kind=timer|timer_done`.

## `display_config` returns `400`

The tool validates strictly and changes nothing on error: `tzOffsetMin` must be an integer
-720..840; `quiet`/`themeSchedule` must be JSON booleans; `quietFrom`/`quietTo` are `HH:MM`
(`00:00..23:59`), must be sent together and must differ; `quietBrightness` 0..100; themes `slate`,
`paper` or `contrast`; a known field with the wrong JSON type is a `400` (never a silent no-op).
Giving `quietFrom`/`quietTo` enables quiet hours even if `quiet:false` is also in the same call;
`quiet:false` alone keeps the stored window. The response is the resulting policy.

## An `ha_event` tap shows `Event failed` or the automation never fires

1. **"Event failed" toast** — HA is unconfigured (`ha_config_get.configured:false`) or the HA
   worker queue is full; nothing was sent. Check `device_status.ha`.
2. **Tap does nothing and logs nothing** — the action row is not an `ha_event` kind, its `event`
   failed validation at `screen_set` (must be `[a-z0-9_]+`, ≤24), or its `data` was an object (must
   be a string, ≤40; an object is rejected at screen-set time).
3. **HA's log shows a 400** — the body is `{"data":"<escaped>"}` (or `{}`); HA event types are
   arbitrary strings so a 400 usually means an HA-side automation/template error, not the device.
4. **The device sent it but nothing reacts** — an automation must listen for that exact event type
   (`POST /api/events/<event>`); `dismiss`/`alert` are unrelated. The device never picks the event
   name or the URL: it is the configured HA endpoint only.

## Reboot loop / watchdog reset

*Cause:* brownout or a watchdog. WiFi association plus a full-screen redraw peaks current beyond a
weak USB port; a blocked LVGL task or a long HA call trips the task watchdog.

1. Power: powered hub or a 5 V/2 A supply; stagger the first flush after WiFi connect.
2. Read the reset reason in the boot log before replacing hardware (`RTCWDT`, `TG0WDT`, `BROWNOUT`).
3. A watchdog after an `ask` is not the worker-pool problem any more: `ask`, `wait_for_answer` and
   `/api/events/wait` run on a short-lived task (I10). Check the async task's stack and the LVGL
   task's stack instead.
4. A watchdog during HA work means the poller blocked too long; HA runs on its own task with bounded
   timeouts.

## The screen is not restored after a reboot

1. The cache is two slots, `/spiffs/screen.0` and `/spiffs/screen.1`, with the active slot named by
   an NVS pointer (`screen_slot`). On mount the log says
   `store: SPIFFS X.X KB used of Y.Y KB`; a mount failure says `store: SPIFFS mount failed: …`
   (partition `storage`, subtype `spiffs`; D11).
2. `store: screen cached (N bytes)` appears on every accepted `screen_set` / `row_update`.
3. After boot, `cyd: restored cached screen rev=N` means it loaded; a device that has never been
   pushed a screen shows the compiled welcome screen instead.
4. `store: cached screen slot N is empty or too large` on load means that slot is corrupt or over the
   read buffer; the device falls back to the other slot, then to the welcome screen. A save writes
   the **inactive** slot, reads it back and only then commits the pointer, so a torn write leaves the
   previous screen intact (I6). A legacy `/spiffs/screen.json` is migrated once into slot 0.

## A tap does nothing

1. **No prompt and no action** — a `status` row with no event binding and a `divider` are inert by
   design.
2. **`toggle`/`stepper` with HA down** — the service call fails, the row shows `-`, and the failure
   is a tool error / event, not a silent success.
3. **Action `kind:"none"`** — visual affordance only.
4. **Touch mapping** — see the touch entry; a tap that lands on the wrong row still logs at INFO.

## Firmware build fails with `file too short` / `file truncated`

*Cause:* Docker Desktop on macOS truncates files written in parallel to a bind-mounted directory
(VirtioFS coherence). Object files are complete on the host and truncated in the archiver's view.

*Fix:* build on a container volume and copy only artifacts back — that is what `scripts/fw-build.sh`
does. Do not “fix” it by disabling parallelism; it is not a race in the code.

## `sdkconfig.defaults` changes are ignored

The build volume keeps `sdkconfig`, and IDF does not re-apply defaults to an existing one. Delete
`sdkconfig` before **and after** copying sources into the container. The second delete matters: a
generated `firmware/sdkconfig` in the working tree gets copied straight back over the defaults and
silently eats a setting (this ate a baud change once on the prior project).

## ESP-IDF build fails in Docker

1. `idf.py fullclean` first — a stale `build/` from another IDF minor version is the usual culprit.
2. Component manager needs network on first build; a locked-down container fails at
   `idf_component.yml` resolution.
3. LVGL, `esp_lvgl_port` and `esp_lcd_ili9341` are pinned exactly. A floating pin silently changes
   the API surface; bump it deliberately and in its own commit (see [THIRD_PARTY.md](THIRD_PARTY.md)).

## Flash succeeds but the device boots the old firmware

1. The app partition is **2.0 MB** (D11); flashing the app image at the wrong offset (`0x10000` is
   correct for this table) leaves the old app in place.
2. `esptool` writes `bootloader.bin` at `0x1000`, `partition-table.bin` at `0x8000`, `cyd4agents.bin`
   at `0x10000`. A partial flash is a boot loop or an old image.
3. There is no OTA and no rollback: only a USB flash changes the firmware (I12).
</content>
