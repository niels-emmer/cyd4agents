# Debugging

Field manual. Symptom → likely cause → what to do. Ordered roughly by how often each one wastes an
hour.

Most hardware entries below were established on the prior `cyd-macropad` project on the same board and
still apply here. The server entries (MCP, HA, DRAM, prompts) are the new failure surface and are
written against the target design. **Status: target (M0–M5).** Nothing here has been run on this
firmware yet; treat entries as the expected behaviour and update them when hardware disagrees.

## First, get the logs

| Want | Do |
|---|---|
| Device serial log | `screen /dev/cu.usbserial-* 115200` — one process only, and the CH340 control lines must be asserted (below) |
| Liveness + heap | `curl -s http://<ip>/health` |
| HA health, revision, pending prompt | `curl -s http://<ip>/api/device -H "Authorization: Bearer <device-token>"` |
| What the device holds on screen | `curl -s http://<ip>/api/screen -H "Authorization: Bearer <device-token>"` |
| The five-second heartbeat | `heap=… free_block=… layout=rev wifi=<ip> ha=up` on the console |
| Why a request failed | the response body (`400` names the field; `401` means the token; `405` means the wrong method) |

Only one process may hold the serial port. A stray `screen` session is the most common cause of
“device not found”. The device logs at boot and then heartbeats; if you attach after boot, wait for a
heartbeat rather than concluding the board is dead.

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
   provisioning line — is lost. The provision script waits and retries for this reason; a single
   attempt always fails.
4. **Nothing new after boot.** The firmware logs at boot and heartbeats every 5 s. Attach and wait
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
[hardware map](ARCHITECTURE.md#hardware-map).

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
   `duty = 0`. Set it explicitly at boot before the first flush; `set_brightness` must not leave it
   at zero after a reboot.
3. **Is the device alive?** If the heartbeat prints and `/health` answers, the bug is in display init
   or flushing, not the network.
4. **`screen_get` still works when the panel is blank.** It tells you the UI model is correct and the
   panel is the problem.

## Colours are inverted or washed out

*Cause:* CYD2USB panel variant. Set the inverted-colour flag for the panel and re-check. Do not
“fix” it by adjusting a theme: this project has no theme, and a colour tuned for one board is wrong on
the other.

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
5. **Credentials are provisioned over serial** (`CYDWIFI <ssid> <password>` → NVS). Re-provisioning
   is the fix for a typo; there is no captive portal to fall back on (D08).

## Device connects, then drops

*Cause:* the DHCP lease moved, or the AP dropped the client.

There is **no mDNS** (D08), so there is nothing to go stale: read the address the device prints —
`joined "<ssid>" ip=… http://…/mcp` on the console, `wifi=<ip>` in the heartbeat — and use that. A
changed lease is the most common cause of “the device went away”; a DHCP reservation is the fix. If
the IP is stable and requests still fail, check the token (`401`) before suspecting the radio.

## Out of DRAM / boot fails with `dram0_0_seg overflowed`

*Cause:* no PSRAM. Every static buffer competes for ~320 KB of DRAM, and the server's 4 KB + 4 KB +
2 KB + model + ring is a deliberate trade against the ~27 KB freed by deleting the host protocol.

*What to read:* the boot log line and the five-second heartbeat.

```
I (812) status: heap=41200 free_block=24576
```

- `heap` trending down over minutes is a leak (something allocating per request in the model or
  protocol path — it must not, I3).
- `free_block` much smaller than `heap` means fragmentation; a 4 KB response cannot be allocated even
  if total heap looks fine.
- `dram0_0_seg overflowed by N bytes` at link time means a static addition does not fit.

*What to do:* measure before changing. The ordered fallbacks are: reduce rows from 8 to 6, slow the
HA poll (5 s → 10 s), drop the HA scenes cache, or move to the ESP32-S3 (PSRAM) variant. Never “fix”
it by making a buffer dynamic or by removing the bearer gate. The heap guard must fail one request
gracefully (`503`/`-32603`) rather than panic.

## Home Assistant is unreachable

Check in this order; each has a distinct signature.

1. **Base URL.** `CYDHA` must be `http://<host>:8123` (no trailing slash). `curl -i
   http://<ha-host>:8123/api/` from a laptop on the same LAN must return **401** — that proves the
   host is right and only auth is missing.
2. **TLS.** The device cannot do a TLS client handshake (~40 KB heap). If HA is HTTPS-only
   internally, M5 is blocked; do not add a “skip verify” flag, and do not switch the whole design to
   agent-side HA (D04).
3. **Token.** A wrong or revoked long-lived token returns **401** from HA. `device_status.ha` is
   `down`; the row shows `—`. Re-provision `CYDHA <url> <ha-token>`.
4. **`device_status.ha` is `unconfigured`** — no `CYDHA` line was ever stored. Provision it.
5. **Reaching HA but every entity is `unavailable`** — an HA-side problem, not the device: check the
   entity id and that the integration is loaded.

A failed poll marks HA down and backs off; recovery is automatic. The row must never block the LVGL
task while HA is slow (I11).

## Bound rows show “—” and a red dot

*Cause:* the poll for that entity failed (HA down, wrong entity id, or a response larger than the
2 KB buffer). Check `device_status.ha` first; if it is `up`, the entity id in the screen is wrong or
the attribute does not exist. Re-post the screen with the right `entity`.

## An MCP client refuses the plain-HTTP remote

*Symptom:* the client errors at connect, or insists on `https://`.

*Cause:* many desktop MCP clients require TLS for a remote server. The device deliberately has none
(D07).

*Action:* bridge on the **agent side**, not on the device:

```sh
npx -y mcp-remote http://<ip>/mcp --header "Authorization: Bearer <device-token>"
```

Do not add TLS to the firmware, and do not expose the device through a public tunnel.

## MCP returns 405

*Cause:* the client is using `GET /mcp` for an SSE stream. This server is stateless POST-only; there
is no SSE (D03). Use a Streamable-HTTP client or `mcp-remote`.

## MCP returns 401 (but `curl /health` works)

*Cause:* the token. `Authorization: Bearer <device-token>` must be on every request; clients sometimes
strip custom headers on redirect or on a second request. Confirm with `curl` and the same header, then
check the client's header configuration. `CYDTOKEN` is stored in NVS; re-provision if it was never
set.

## `ask` times out at 25 s

*Cause:* the per-call window, not a broken prompt.

- The tool returns `{"promptId":"p7","timeout":true}` and **the prompt stays on screen**. Call
  `wait_for_answer` (another ≤25 s) or `cancel_prompt`.
- If the **client** reports a timeout at ~10–30 s, its HTTP timeout is too short: the response is a
  normal POST body held for up to 25 s. Set the client timeout to **≥30 s**.
- If the prompt never appeared, check the response and `device_status.pendingPrompt`; a `400` means
  the options were invalid, and whether a replaced prompt surfaces as a distinct result is an open
  question (see MCP-API).
- A prompt that is never answered auto-cancels after 5 minutes; the modal disappearing on its own is
  expected.

## A second `ask` replaced the first

*Cause:* one pending prompt at a time (I4). The first call resolves as replaced and an event is
emitted; the panel shows the second question. This is by design, not a race. Agents that need to
serialise should wait for `wait_for_answer` rather than firing a new `ask`.

## `400` on a screen (oversized or unknown field)

The body names the field, e.g. `{"error":"bad_request","detail":"unknown field rows[2].colour"}`.

1. **Request body > 4096 bytes or screen > 3072 bytes** — the detail says which. Reduce rows or text;
   the limits exist because the receive buffer is 4 KB (I3).
2. **Unknown field** — you are sending pixels, colours, coordinates or a typo (`colour`, `x`, `width`,
   `image`). Screens carry values, not presentation (I2).
3. **More than 8 rows**, a too-long `title`/`label`/`value`, or a bad id — the detail names it.
4. **Unknown `tone`** — use `ok`, `warn`, `err` or `muted`.
5. A rejected document changes nothing; the previous screen stays. There is no partial apply.

## Events are missing / `afterSeq` behaves oddly

1. **Ring overflow.** Capacity 16. More than 16 events between reads drops the oldest; `seq` jumps
   and the heartbeat's dropped count rises. Use `nextSeq` as the cursor, not a fixed window.
2. **Reboot.** The ring is RAM-only; `seq` restarts. There is no persistent event history (deferred).
3. **You read with `after=0`** and got only the retained 16 — that is the whole ring, not a bug.
4. If `seq` is not increasing at all, taps are not reaching `events.c`; go back to the touch entry.

## Reboot loop / watchdog reset

*Cause:* brownout or a watchdog. WiFi association plus a full-screen redraw peaks current beyond a
weak USB port; a blocked LVGL task or a long HA call trips the task watchdog.

1. Power: powered hub or a 5 V/2 A supply; stagger the first flush after WiFi connect.
2. Read the reset reason in the boot log before replacing hardware (`RTCWDT`, `TG0WDT`, `BROWNOUT`).
3. A watchdog after an `ask` usually means a handler blocked the HTTP/LVGL path instead of using the
   async API (I10).
4. A watchdog during HA work means the poller blocked too long; keep HA on its own task with bounded
   timeouts.

## The screen is not restored after a reboot

1. Heartbeat `layout=0` means no cache was found. `store: mounted: N/M bytes used` on a device that
   has been pushed a screen means the store is not writing.
2. `store: cached N bytes in slot S` should appear on every accepted `screen_set`, and
   `loaded N cached bytes from slot S` after boot. Missing either means the SPIFFS mount failed —
   look for `storage mount failed` above it (partition `storage`, subtype `spiffs`; D11).
3. `slot 0 unreadable; using the previous document` means a write was interrupted; the device is
   rendering the older revision on purpose (I6).
4. A device that has never been pushed a screen shows the compiled default; the boot log says
   `renderer ready (default)`.

## A tap does nothing

1. **No prompt and no action** — a `status` row with no event binding and a `divider` are inert by
   design.
2. **`toggle`/`stepper` with HA down** — the service call fails, the row shows `—`, and the failure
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
2. `esptool` writes `bootloader.bin` at `0x0`, `partition-table.bin` at `0x8000`, `cyd4agents.bin` at
   `0x10000`. A partial flash is a boot loop or an old image.
3. There is no OTA and no rollback: only a USB flash changes the firmware (I12).
</content>
