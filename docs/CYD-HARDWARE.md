# CYD hardware field guide

Everything learned the hard way on the **Sunton ESP32-2432S028R "CYD"** during the
`cyd4agents` project (v0.2.8, Dec 2026). Written so a brand-new project on the same
board does not re-run the same debugging.

**The unit this was proven on:** original **micro-USB** CYD, ESP32-WROOM-32, 4 MB flash,
**no PSRAM**, ILI9341 panel, XPT2046 touch, CH340 USB-UART, MAC `78:1c:3c:2c:62:e4`
(that MAC is reference-unit only — do not hardcode it). Findings were verified on
hardware, not inferred from data sheets.

> **Board-variant warning:** dual-USB "CYD2USB" boards ship **ST7789** or **ILI9342**
> panels (often inverted). The original micro-USB boards are **ILI9341**. A wrong panel
> driver gives a **white screen** while the device is healthy and logging. Identify by
> behaviour, not silkscreen.

---

## 1. Hardware map (pin definitions)

| Function | Pins | Bus / note |
|---|---|---|
| Display (ILI9341) | SCK **14**, MOSI **13**, MISO **12**, CS **15**, DC **2** | **SPI2 / HSPI**, 40 MHz, mode 0 |
| Backlight | **21** | LEDC PWM, 5 kHz, 8-bit |
| Touch (XPT2046) | CLK **25**, MOSI **32**, MISO **39**, CS **33**, IRQ **36** | **SPI3 / VSPI**, 2 MHz, mode 0 |
| RGB status LED | R **4**, G **16**, B **17** | **active-low**, LEDC |
| microSD (unused) | CS **5**, CLK **18**, MISO **19**, MOSI **23** | VSPI, separate CS |
| Speaker | **26** | 8002A amplifier on DAC2 |
| LDR | **34** | ADC, input-only |
| BOOT button | **0** | strapping pin |
| Free | **22**, **27**; **35** input-only | — |

**Hard rule: display and touch are on two separate SPI buses.** Sharing one bus (using
SPI2 for touch) hangs the display mid-init and looks exactly like a dead board. Two
`spi_bus_config_t` instances and two `spi_bus_initialize()` calls.

- Display: `spi_bus_initialize(SPI2_HOST, ..., SPI_DMA_CH_AUTO)`
- Touch: `spi_bus_initialize(SPI3_HOST, ..., SPI_DMA_DISABLED)`

GPIO36 is input-only and has no internal pull-up. Configure touch IRQ with
`pull_up_en = GPIO_PULLUP_DISABLE` (the XPT2046 module pulls it up externally). Otherwise
the boot log shows `gpio_pullup_en(89): GPIO number error`, which hides real GPIO errors.

---

## 2. Display — ILI9341, landscape 320×240

### Geometry and orientation

- Glass is **320×240 landscape**. LVGL `hres = 320`, `vres = 240`.
- Configure panel and LVGL to match: `swap_xy = false`, `mirror_x = false`, `mirror_y = false`.
- **No hardware reset pin.** Use `reset_gpio_num = -1`; reset is a software command.
- **Colour order is RGB, not BGR.** With BGR, red renders blue.
- **Inversion off** (`esp_lcd_panel_invert_color(panel, false)`).
- **MADCTL (`0x36`) is inert on this unit.** A raw sweep through `0x48, 0x08, 0x28, 0x00,
  0xE8` and `esp_lcd_panel_mirror()` both left the image unchanged. Do **not** try to fix
  orientation with a register or with `esp_lvgl_port`'s `rotation.mirror_x` (it just
  forwards to `esp_lcd_panel_mirror` / MADCTL).

### The mirror fix is software, in the flush callback

The image is horizontally mirrored unless corrected at the pixel level. Wrap the LVGL
flush callback (`mirror_flush()`), reverse each row in the buffer, and remap the flushed
area's x-range:

```c
// reverse each row of px_map (width = area width)
for (int row = 0; row < height; row++) {
    uint16_t *line = pixels + (size_t)row * width;
    for (int x = 0; x < width / 2; x++) {
        uint16_t t = line[x];
        line[x] = line[width - 1 - x];
        line[width - 1 - x] = t;
    }
}
lv_area_t mirrored = *area;
mirrored.x1 = 320 - 1 - area->x2;
mirrored.x2 = 320 - 1 - area->x1;
downstream_flush(display, &mirrored, px_map);
```

Row-reversal alone is only correct for full-width bands; the **x-remap** is what makes
sub-rectangle flushes land correctly. Install it with:

```c
s_downstream_flush = lv_display_get_flush_cb(s_display);
lv_display_set_flush_cb(s_display, mirror_flush);
```

**Symptom of a wrong geometry:** image fills about **three-quarters** of the width with a
band of noise. That is a 240-wide framebuffer on 320-column glass (80 px of stale GRAM).
Never reach for MADCTL first.

### Washed-out / grey blacks — the VCOM + gamma table

`esp_lcd_ili9341` 2.1.0's default init table leaves this panel's blacks lifted: dark pixels
render mid-grey and the whole UI looks "washed out". Proof: a flush-hook framebuffer
capture showed true `#0b0f14` while the glass looked grey — so it is **panel init, not
the renderer and not the theme**.

Fix: pass the classic CYD / Adafruit / ESPHome vendor init sequence through
`ili9341_vendor_config_t.init_cmds`. This is the exact table that works:

```c
static const ili9341_lcd_init_cmd_t cyd_init_cmds[] = {
    {0xCF, (uint8_t[]){0x00, 0xC1, 0x30}, 3, 0},
    {0xED, (uint8_t[]){0x64, 0x03, 0x12, 0x81}, 4, 0},
    {0xE8, (uint8_t[]){0x85, 0x00, 0x78}, 3, 0},
    {0xCB, (uint8_t[]){0x39, 0x2C, 0x00, 0x34, 0x02}, 5, 0},
    {0xF7, (uint8_t[]){0x20}, 1, 0},
    {0xEA, (uint8_t[]){0x00, 0x00}, 2, 0},
    {0xC0, (uint8_t[]){0x23}, 1, 0},
    {0xC1, (uint8_t[]){0x10}, 1, 0},
    {0xC5, (uint8_t[]){0x3E, 0x28}, 2, 0},   // VCOM
    {0xC7, (uint8_t[]){0x86}, 1, 0},
    {0xB1, (uint8_t[]){0x00, 0x18}, 2, 0},
    {0xB6, (uint8_t[]){0x08, 0x82, 0x27}, 3, 0},
    {0xF2, (uint8_t[]){0x00}, 1, 0},
    {0x26, (uint8_t[]){0x01}, 1, 0},
    {0xE0, (uint8_t[]){0x0F, 0x31, 0x2B, 0x0C, 0x0E, 0x08, 0x4E, 0xF1,
                       0x37, 0x07, 0x10, 0x03, 0x0E, 0x09, 0x00}, 15, 0},
    {0xE1, (uint8_t[]){0x00, 0x0E, 0x14, 0x03, 0x11, 0x07, 0x31, 0xC1,
                       0x48, 0x08, 0x0F, 0x0C, 0x31, 0x36, 0x0F}, 15, 0},
};
```

**Rule:** fix the panel init, never lighten the theme to compensate — that only looks
right on one board.

### Exact ESP-IDF display configuration

Components (pinned — LVGL API churn is real):

```yaml
# firmware/main/idf_component.yml
dependencies:
  idf: ">=6.0.0"
  lvgl/lvgl: "9.6.0"
  espressif/esp_lvgl_port: "2.9.0"
  espressif/esp_lcd_ili9341: "2.1.0"
```

Panel setup:

```c
// bus: SPI2_HOST, sclk 14, mosi 13, miso 12, max_transfer_sz = draw buffer bytes
// io:  dc 2, cs 15, pclk 40 MHz, cmd 8 bits, param 8 bits, spi_mode 0, queue 10
// panel: reset_gpio_num = -1
//        rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB
//        bits_per_pixel = 16
//        vendor_config = &vendor_config  (points at the init_cmds table above)
// then: reset -> init -> invert_color(false) -> swap_xy(false)
//       -> mirror(false,false) -> set_gap(0,0) -> disp_on_off(true)
```

LVGL port:

```c
lvgl_port_cfg_t port_config = ESP_LVGL_PORT_INIT_CONFIG();
port_config.task_priority = 4;
port_config.task_stack = 10240;   // 10 KB — see "tap reboot" below
port_config.task_affinity = 0;
port_config.timer_period_ms = 5;

lvgl_port_display_cfg_t display_config = {
    .io_handle = io,
    .panel_handle = panel,
    .buffer_size = 320 * 20,          // 20 lines = 12,800 bytes
    .double_buffer = false,
    .hres = 320,
    .vres = 240,
    .monochrome = false,
    .rotation = {.swap_xy = false, .mirror_x = false, .mirror_y = false},
    .flags = {.buff_dma = true, .swap_bytes = true},
};
```

- **Partial buffer only, ≤ 15 KB.** No PSRAM: never allocate a full 320×240×2 = 150 KB
  framebuffer. 20 lines = **12,800 bytes** is the working size; a `_Static_assert` guards
  the bound.
- `swap_bytes = true` is required (LVGL native little-endian RGB565 vs panel order).

### Backlight

- GPIO **21**, `ledc` low-speed timer 0, **8-bit**, **5 kHz**, channel 0.
- `duty = 255 * percent / 100`; clamp percent to 0..100.
- Init sets 100 %; if you persist brightness in NVS, restore it after display init. A
  blank screen with a working panel is usually duty = 0.

### Tap handler reboot → LVGL task stack

**Symptom:** tapping a button logs the tap event, then the board reboots (panel flashes
back to the welcome screen). The next log line is a fresh boot with no screen-set line in
between.

Cause: tap handlers run on the LVGL task. Building a `~2 KB` struct on its stack plus
LVGL call depth overflowed the port's default **6 KB** stack. The working stack is
**10 KB** (`port_config.task_stack = 10240`). If you add a large local to a tap/flush
handler, raise the stack.

### LVGL memory config (important on 4 MB / no-PSRAM boards)

ESP-IDF Kconfig in `sdkconfig.defaults`:

```ini
CONFIG_IDF_TARGET="esp32"
CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ_240=y
CONFIG_ESPTOOLPY_FLASHSIZE_4MB=y
CONFIG_COMPILER_OPTIMIZATION_SIZE=y

CONFIG_ESP_MAIN_TASK_STACK_SIZE=6144
CONFIG_FREERTOS_HZ=1000

CONFIG_LV_COLOR_DEPTH_16=y
# Use the ESP-IDF heap instead of LVGL's fixed 64 KB built-in pool.
# This frees ~64 KB of static DRAM for the rest of the firmware.
CONFIG_LV_USE_CLIB_MALLOC=y
CONFIG_LV_USE_BUILTIN_MALLOC=n
CONFIG_LV_FONT_MONTSERRAT_10=y
CONFIG_LV_FONT_MONTSERRAT_12=y
CONFIG_LV_FONT_MONTSERRAT_14=y
CONFIG_LV_FONT_MONTSERRAT_20=y
CONFIG_LV_FONT_MONTSERRAT_28=y
CONFIG_LV_USE_LOG=y
CONFIG_LV_LOG_LEVEL_WARN=y
CONFIG_LV_USE_ASSERT_NULL=n
CONFIG_LV_USE_ASSERT_MALLOC=n

CONFIG_LOG_DEFAULT_LEVEL_INFO=y
CONFIG_LOG_MAXIMUM_LEVEL_DEBUG=y
CONFIG_SPIFFS_OBJ_NAME_LEN=32
```

Fonts: only Montserrat **10/12/14/20/28** are baked in. They do **not** contain an em
dash `—`; render a plain ASCII `-` for missing/offline values (or widen the glyph range
deliberately and check flash size).

---

## 3. Touch — XPT2046 (resistive, single-point)

- **SPI3 / VSPI**, 2 MHz, mode 0, own CS (33), IRQ on GPIO 36 (poll it, no interrupt
  needed; `intr_type = GPIO_INTR_DISABLE`).
- 12-bit samples: send 3-byte transaction `{CMD, 0, 0}`, read `((rx[1]<<8)|rx[2]) >> 3`.
- Commands used: **`0x90` = X**, **`0xD0` = Y**.
- Only sample when IRQ reads low (pressed).
- **No X mirror in touch code.** The display flip is applied to pixels in `display.c`, so
  LVGL logical x already equals physical x. Adding a flip here made every press land on
  the mirrored control (found on hardware).
- Calibration ranges are **per board** — never copy another board's numbers. Defaults that
  worked on the reference unit:

```c
#define XPT_RAW_X_MIN 280
#define XPT_RAW_X_MAX 3860
#define XPT_RAW_Y_MIN 340
#define XPT_RAW_Y_MAX 3860
```

Map linearly with clamping to `0..319` and `0..239`. A reversed film needs its min/max
swapped, not another flip. An off-by-constant is the active area under the bezel — measure.

- **Log every touch at INFO** — the single best calibration/debug tool:

```
I (1234) touch: down raw=(3100,1900) -> (285,120)
```

Tap four corners; the raw and mapped pairs immediately confirm or refute the mapping.

- Resistive touch is poor for typing. Avoid free-text input; use buttons / choices with
  generous hit targets (the contrast theme used 44 px rows). A short debounce/edge
  detection is enough; avoid double-firing on release (`was_pressed` state covers it).

---

## 4. Status LED and other peripherals

- RGB LED is **active-low**: R GPIO 4, G GPIO 16, B GPIO 17. With LEDC, `duty = 255 -
  brightness`. Channels 1–3 share low-speed timer 0 with the backlight (channel 0) — init
  the LED **after** the display. Semantic states used: green idle, amber prompt, red
  error/HA-down, blue agent call (brief). Compute from state on a timer, not a polling
  loop.
- Speaker: GPIO 26 through an 8002A amp on DAC2. Wired but unused in cyd4agents.
- LDR: GPIO 34 (ADC, input-only).
- microSD: shares VSPI with touch, separate CS 5. Unused.
- Only GPIO 22, 27, 35 remain free (35 input-only).

---

## 5. Flash, partitions, build

### Partition table

4 MB flash, **no OTA** (updates are USB only):

```csv
# Name,     Type, SubType, Offset,   Size,     Flags
nvs,        data, nvs,     0x9000,   0x6000,
factory,    app,  factory, 0x10000,  0x200000,   # 2.0 MB app
storage,    data, spiffs,  0x210000, 0x1F0000,   # ~1.94 MB SPIFFS
```

Use `CONFIG_PARTITION_TABLE_CUSTOM=y` and the file name in `sdkconfig.defaults`.

### Build in Docker (pin the compiler)

- Image `espressif/idf:release-v6.2` (ESP-IDF 6.2).
- **Build on a container volume, not a bind mount.** Docker Desktop on macOS truncates
  files written in parallel to a bind mount → `ranlib: file truncated` / `file too short`
  on a source tree that is fine. Copy sources in, build, copy the three artifacts out.
- **Delete `sdkconfig` before AND after copying sources in.** A persisted `sdkconfig`
  silently ignores changes to `sdkconfig.defaults`; a generated `sdkconfig` copied back
  into the tree eats settings. Commit `sdkconfig.defaults`; never commit `sdkconfig`.
- Pin LVGL / `esp_lvgl_port` / `esp_lcd_ili9341` exactly; a floating pin silently changes
  the API surface.
- If a stale build folder from another IDF minor version exists, `idf.py fullclean` first.

### Flash from the host (macOS)

Docker **cannot** see `/dev/cu.usbserial-*` on macOS — build in the container, flash on
the host with `esptool.py`:

```sh
esptool.py --chip esp32 -p /dev/cu.usbserial-XXXX -b 460800 \
  --before default-reset --after hard-reset \
  write-flash --flash-mode dio --flash-freq 40m --flash-size 4MB \
  0x1000  bootloader.bin \
  0x8000  partition-table.bin \
  0x10000 app.bin
```

Offsets matter: ESP32 bootloader at **`0x1000`** (not `0x0`), partition table `0x8000`,
app `0x10000` (matching `partitions.csv`). Wrong offset = old firmware still boots.

### CH340 serial traps

CH340 VID/PID `1a86:7523`. Several identical-silence traps were hit for real:

1. **DTR / RTS logic.** For reading logs with `screen`/`cu`, **both DTR and RTS must be
   asserted** — measured sweep: only `{dtr:true, rts:true}` produced any bytes; the other
   three combos produced 0 bytes. (In the auto-reset circuit, RTS = EN/reset and DTR = IO0/
   boot-mode.) To reset and capture the ROM banner, pulse **RTS only** with DTR deasserted;
   a DTR pulse puts the board in ROM download mode.
2. **Writing to the device from a host/browser (provisioning) is the opposite:** on this
   board's CH340, with DTR and RTS **asserted** the RX path goes **mute**. The browser
   setup form releases both signals after opening the port (`setSignals({dataTerminalReady:
   false, requestToSend: false})`, best-effort) so its writes land.
3. **Use `/dev/cu.usbserial-*`, not `/dev/tty.usbserial-*`.** `tty` closes on carrier loss;
   `cu` is the long-lived path.
4. **Opening the port reboots the board**, so the first ~2.5 s of bytes are lost. Wait for
   boot to settle before writing a provisioning line. Attach and wait for a heartbeat
   before concluding the board is dead.
5. Only **one** process may hold the port (a stray `screen` session is the usual "device
   not found").
6. Cable must be a **data** cable. Dual-USB boards with a USB-C→USB-C cable don't power on
   (no CC resistors): use USB-A→USB-C.

### Power

WiFi association plus a full-screen flush can brown out a weak USB port. Reset reason
`0xf (RTCWDT_BROWN_OUT_RESET)` / `Brownout detector was triggered` = supply, not firmware.
Use a powered 5 V/2 A supply or powered hub. Don't lower TX power to mask it.

---

## 6. WiFi, discovery, provisioning

- **2.4 GHz only**, WPA2 or mixed; **WPA3-only fails**; channels 12–13 need the right
  country code; AP/client isolation on guest networks blocks device-to-host traffic.
- **No TLS on the device** (~40 KB heap for a client handshake; plain HTTP is a LAN
  decision). Do not port-forward or tunnel the board.
- **No mDNS** in cyd4agents: `espressif/mdns` measured ~50 KB static DRAM. Instead:
  `esp_netif_set_hostname()` sets DHCP hostname (option 12, e.g. `cyd4agents`) before the
  station starts, and a DHCP reservation keeps the lease stable. Where the router
  registers local DNS, `<hostname>.lan` resolves; otherwise use the printed IP.
- **No captive portal, no BLE, no SSDP/UPnP.**

### Unprovisioned boot loop (lwIP init order)

A board with no stored WiFi credentials looped every ~2.6 s:

```
assert failed: tcpip_send_msg_wait_sem ... (Invalid mbox)
rst:0xc (SW_CPU_RESET)
```

Cause: `esp_netif_init()` and the default event loop lived **after** the credential check,
so lwIP never initialised when there were no credentials, yet the HTTP server still
started and called `socket()`. **Fix:** initialise lwIP + default event loop
**unconditionally before** the station and the HTTP server (idempotently), and have the
HTTP server refuse to start (logged) if the stack is missing. Then an unprovisioned board
boots to its cached/local screen and stays up, so serial provisioning has time to work.
The HA poller starts only if the station started.

### Serial provisioning protocol (if you keep the same pattern)

115200 baud, one line at a time, `\r\n` accepted. At 115200 the hardware RX FIFO (128 B)
fills in ~11 ms, and a 50 ms polling period shredded a 300-byte line into fragments
(39/167/843 bytes). **Poll the ROM RX FIFO every 2 ms** (or use a proper UART driver),
keep a 1024-byte line buffer, discard any over-long or control-byte line whole.

`CYDPROV <json>` — any subset of fields, SSID/password as a pair:

| Field | Limit |
|---|---|
| `ssid` | ≤ 32 |
| `password` | ≤ 64 |
| `ha_url` | ≤ 96, must be plain `http://` |
| `ha_token` | ≤ 512 |
| `device_token` | 16–64 hex chars |

Success line: `provisioned wifi=<0/1> ha=<0/1> token=<0/1>` then `esp_restart()`.
Invalid document → `CYDPROV rejected: <reason>`, stored nothing (whole-document reject).
Legacy lines: `CYDWIFI <ssid> <password>`, `CYDHA <url> <token>`, `CYDTOKEN <token>`,
`CYDRESTART`. Never echo a credential value to the console; log only received lengths.

On the next boot: `joined "<ssid>" ip=<ip> http://<ip>/mcp`. With no token ever set, the
firmware generates a 32-hex token and prints `generated api token: <hex>` **once**.

---

## 7. Browser web-flasher (the part to copy)

The `docs/flasher/` directory in cyd4agents is a **static site** — no backend, no account,
no telemetry, no build step. Published with GitHub Pages (`build_type=workflow`, uploads
the directory as the site root). It uses **esp-web-tools** (Web Serial API), which needs
a **secure context** (HTTPS or `http://localhost`) and a **Chromium** browser (Chrome/Edge;
Safari/Firefox cannot flash).

### Option A — plain esp-web-tools install button

Minimal page + manifest:

```html
<script type="module" src="vendor/esp-web-tools/install-button.js"></script>
<esp-web-install-button manifest="manifest.json">
  <button slot="activate">Install firmware</button>
  <span slot="unsupported">Web Serial is a Chromium feature.</span>
  <span slot="not-allowed">Flashing needs HTTPS or localhost.</span>
</esp-web-install-button>
```

```json
{
  "name": "my-cyd-app",
  "version": "0.1.0",
  "new_install_prompt_erase": true,
  "builds": [
    {
      "chipFamily": "ESP32",
      "parts": [
        { "path": "bin/bootloader.bin",      "offset": 4096  },
        { "path": "bin/partition-table.bin", "offset": 32768 },
        { "path": "bin/my-cyd-app.bin",      "offset": 65536 }
      ]
    }
  ]
}
```

Offsets are decimal bytes = the same as `esptool`'s `0x1000 / 0x8000 / 0x10000`. The
browser installer is esptool with the same addresses.

- **Vendor the installer instead of using a CDN.** `install-button.js` was the
  self-contained ES-module bundle of `esp-web-tools@10.5.2`:
  `https://esm.sh/esp-web-tools@10.5.2/es2022/dist/web/install-button.bundle.mjs`
  (single file, no imports, SHA-256 `b7d41724d6e9d941ef7d3a56532c834393fa1518cbd93395b343acfecd686dde`,
  Apache-2.0 — ship its LICENSE beside it). Bump the pin deliberately and re-test in a
  browser.
- **`new_install_prompt_erase: true`** shows an *Erase device* checkbox. Leave unchecked
  to keep NVS (WiFi/config/token) across upgrades; check to wipe.
- Copy the three built artifacts into `bin/`; keep the manifest version in sync with the
  page's displayed version. Verify locally:
  `python3 -m http.server -d docs/flasher 8000`, open `localhost:8000` (button live),
  check `manifest.json` and each `bin/` file return 200, and after deploy curl the live
  URLs.

### Option B — also provision from the same page over Web Serial

This is the full onboarding in cyd4agents and it worked end to end (except the native port
picker, which needs a human click). Design worth reusing:

1. Page generates a **32-hex token** with `crypto.getRandomValues` (16 bytes → hex) and
   prefills the token field. Editable; accepts 16–64 hex. Cleared field is valid and falls
   back to capturing the board's one-time `generated api token: <hex>` line.
2. Mirror the firmware's field limits **in the page** (see §6 table) so invalid values are
   rejected before a port is opened.
3. On submit: `navigator.serial.requestPort()`, `port.open({ baudRate: 115200, bufferSize:
   4096 })`.
4. **Release DTR and RTS** after opening (`setSignals({dataTerminalReady:false,
   requestToSend:false})`, wrapped in try/catch — not every Chromium exposes it), because
   asserted lines mute the board's RX path.
5. Start reading **immediately** (a fresh board prints `generated api token:` during boot),
   decode streaming UTF-8, keep the last ~16 KB.
6. Wait **~2.5 s** for boot settle after opening (opening resets the board). Write
   `CYDPROV ${JSON.stringify(payload)}\r\n`.
7. **Resend every ~1.5 s** until `provisioned wifi=...` is seen (CH340 drops/splits bytes;
   each attempt is idempotent, and a retry that lands after restart is ignored). Give up
   after ~45 s.
8. Keep reading **through the board's restart** for up to ~20 s to catch
   `joined "<ssid>" ip=<ip>`.
9. Render a connection card: IP, URL, token, copyable agent snippets, and a QR code of the
   URL. Never log the token, never put it in a URL/QR, never store it in localStorage or
   cookies; write it to the DOM with `textContent`. QR generator was vendored
   (`qrcode-generator@1.4.4`, MIT, no CDN).
10. Add a `?demo=1` mode that renders the card with sample values and touches no serial
    port — this is how layout checks/screenshots run headlessly at 1280 px and 390 px.

### What the cyd4agents flasher actually contains (concrete reference)

Layout (`docs/flasher/`): `index.html` (all markup + inline CSS, no external fonts/CDN, no
build step), `setup.js` (ES module, provisioning + card), `setup.test.mjs` (host tests),
`manifest.json`, `bin/{bootloader,partition-table,cyd4agents}.bin`,
`img/dashboard.png` (hero image copied from `sim/reference/dashboard.png`),
`vendor/esp-web-tools/` (`install-button.js` + Apache-2.0 LICENSE),
`vendor/qrcode/` (`qrcode.js` 1.4.4 + MIT LICENSE).

Page flow: hero (version badges, board spec, hero screenshot) → **Step 1 Flash**
(`esp-web-install-button` + install-help line about leaving *Erase device* unchecked) →
*How to flash* (3 steps: connect with data cable, pick port, wait for Done) → *What you
need* (Chrome/Edge desktop, data cable, CH340/CH341 driver, 5 V over USB only, 2.4 GHz
WiFi; aside warning about dual-USB CYD2USB/ST7789 panels) → **Step 2 Configure** (form +
"prefer a terminal?" aside with the `CYDPROV` line) → connection card (hidden until
success) → FAQ (Web Serial browsers, erase vs keep NVS, white screen/board variant, no
serial port listed, no OTA, no terminal needed, privacy).

Form behaviour (all in `setup.js`):

- Fields: SSID (maxlength 32), password (maxlength 64, empty allowed = open network),
  HA base URL (maxlength 96, `http://` only), HA long-lived token (maxlength 512),
  device token (maxlength 64, prefilled 32-hex, **Regenerate** button).
- Inline validation before opening any port, with `aria-invalid`, hint-text replacement,
  focus on the first error, `novalidate` on the form: SSID ≤32, password ≤64, SSID
  required if a password is given, URL must start `http://` (an `https://` value gets
  "the board has no TLS client"), URL ≤96, URL has no whitespace/quotes/backslashes,
  token ≤512, device token 16–64 hex or empty, at least one field filled.
- Payload contains only non-empty fields; SSID and password are sent as a pair;
  `device_token` omitted if cleared (board generates and prints one once).
- Guard before `requestPort()`: `"serial" in navigator`, else "use desktop Chrome or
  Edge"; `window.isSecureContext`, else "needs HTTPS or localhost".

Serial write (exact constants that worked): baud **115200**, `port.open({ bufferSize:
4096 })`; release DTR+RTS (try/catch); read loop starts **before** writing and keeps
the last **16 KB** of decoded text; wait **2500 ms** boot settle; write
`CYDPROV ${JSON.stringify(payload)}\r\n`; resend every **1500 ms**; give up at **45 s**
without the ack; after ack keep reading up to **20 s** for the join line. Pure regex
parsers:

```js
const ack    = /provisioned wifi=(\d) ha=(\d) token=(\d)/;
const joined = /joined "([^"]*)" ip=(\d{1,3}(?:\.\d{1,3}){3})/;
const token  = /generated api token: ([0-9a-fA-F]{16,64})/;
```

The read loop captures the generated token immediately so later boot lines cannot push
it out. After the ack, the token shown is the one that was written (`token=1` + sent
value), else the captured generated token, else unknown. Error mapping: `NotFoundError`
→ "No port selected"; `InvalidStateError`/`NetworkError` → "Lost the serial port.
Unplug and replug…"; no ack → "No acknowledgement from the board. Check that nothing
else holds the serial port."

Connection card (`showConnection`): three states — **Connected** (IP seen), **Saved**
(no IP in 20 s), **Demo preview**; the title/lede change accordingly. IP shows
`Not seen on serial` when absent; token shows `Set earlier — not printed again` when
unknown and its Copy button is disabled. MCP/QR/snippets are hidden when no IP. With an
IP it renders: IP, MCP endpoint `http://<ip>/mcp`, token, SVG QR (qrcode-generator,
cellSize 8, margin 4, scalable, alt text), and two copyable snippets:

```text
claude mcp add --transport http cyd4agents http://<ip>/mcp --header "Authorization: Bearer <token>"
```

```json
{ "mcpServers": { "cyd4agents": { "type": "http", "url": "http://<ip>/mcp",
  "headers": { "Authorization": "Bearer <token>" } } } }
```

When the token is unknown the snippets use `Bearer <device-token>`. Copy buttons use
`navigator.clipboard.writeText` with a hidden-textarea `execCommand("copy")` fallback
and a 1.4 s "Copied" label. The card notes the DHCP hostname `cyd4agents` /
`http://cyd4agents.lan/mcp` and tells the user to save the token in a password manager.
The `?demo=1` token is assembled at runtime (`["01234567","89abcdef",…].join("")`) so
the repo never contains a 32-hex literal; demo scrolls the card into view respecting
`prefers-reduced-motion`.

Host tests: `node --test docs/flasher/setup.test.mjs` covers the exported pure helpers
`generateDeviceToken(byteLength=16)`, `isValidDeviceToken`, `parseProvisionAck`,
`parseJoined`, `parseGeneratedToken`, `buildSnippets` (with a real token and with the
`<device-token>` placeholder), including an SSID with spaces. `setup.js` guards its
DOM init with `if (typeof document !== "undefined")` so importing it from Node does not
touch the DOM.

Deploy workflow (`.github/workflows/pages.yml`): triggers on push to `main` touching
`docs/flasher/**` or the workflow file, plus `workflow_dispatch`. Permissions:
`contents: read`, `actions: read`, `pages: write`, `id-token: write` — **`actions: read`
is required** because `deploy-pages` lists the run's `github-pages` artifact through the
Actions API; without it the deploy 403s with "No artifacts named github-pages were
found". Concurrency group `pages`, `cancel-in-progress: false`. Steps: `checkout@v4`,
`configure-pages@v5`, `upload-pages-artifact@v5` with `path: docs/flasher`,
`deploy-pages@v5`. Repository Pages is set to `build_type=workflow` (no branch-folder
publishing).

Release update runbook: build from the clean release commit (`git switch main && git
pull && npm run fw:build` — never ship a stale `firmware/build/`); copy
`bootloader.bin`, `partition-table.bin`, `cyd4agents.bin` into `docs/flasher/bin/`;
sanity-check sizes (v0.2.8: bootloader 26,048 B, partition table 3,072 B, app
1,506,944 B ≈ 1.43 MB); bump the version in **both** `manifest.json` and `index.html`
(badge, install-card label, hero meta line, release link, `og:description`);
verify locally (`python3 -m http.server -d docs/flasher 8000`, button enabled at
`http://localhost:8000/`, `?demo=1` at 1280 px and 390 px, `curl -sI` for
`manifest.json` and each `bin/` file returns 200, `node --test`; then
`npm run check:docs` and `npm run check:secrets`); commit and push to `main`; confirm
the live URLs return 200 for index, manifest and all three bins.

Verification limits: the native Web Serial port picker cannot be driven by automation.
Headless checks cover the page around it — render, empty console, no horizontal overflow
(`document.documentElement.scrollWidth === clientWidth`) at 1280 px and 390 px, the demo
card, copyable snippets, and the QR decoding to the MCP URL. A real `CYDPROV`
round-trip still needs a board, a human click on **Provision over USB**, and the OS
port dialog.

---

## 8. Memory budget on ESP32 (no PSRAM)

- 520 KB SRAM total, roughly ~320 KB usable DRAM at runtime; 4 MB flash.
- Measured idle heap on the accepted unit with HTTP server + LVGL + store: ~**105–108 KB
  free / ~94 KB largest block** after switching LVGL to the ESP-IDF heap (freed ~64 KB
  `.bss`) and moving rare buffers to per-use heap.
- Keeping the device an HTTP server is feasible if you keep everything **bounded**:
  ~4 KB request body buffer, 16 KB transient response buffer (stream large replies instead
  of allocating one giant buffer), 2 KB reusable client-response buffer. Freed before the
  handler returns.
- **Heap guard:** refuse heavy work when free heap < **12 KB** or largest free block <
  **6 KB**, returning a structured `503`/error instead of gambling on an allocation. Below
  half those floors = critical (LED red, refuse allocating work). Reads stay allowed.
  Never "fix" OOM by removing the guard or raising buffers blindly.
- **Task stacks that bit:**
  - `esp_http_server` worker: **6144 B** (default). Never build a large local struct there
    and never call `lv_refr_now()` or `esp_http_client_perform()` there (both overflowed
    and produced misleading crashes). A flush-triggered render needed its own **14 KB**
    task.
  - Main task: 6144 B. Don't put two `2 KB` screen structs on it at boot (boot loop
    signature: `renderer ready` then a fresh boot; read fields with small accessors).
  - LVGL task: 10 KB (see tap reboot).
  - Dedicated network worker for HA/client calls: 8 KB, with a bounded queue drained off
    the LVGL task. If a tap blocks on network, the panel freezes.
  - Serial provisioning task: 8 KB; line buffer allocated from heap only while bytes arrive.
- **Post-reboot state:** render the cached/local screen **before** the network starts, so
  the board is a working offline display.

---

## 9. HTTP stack gotchas (esp_http_server)

- **No chunked request decoder.** Any request with `Transfer-Encoding: chunked` gets a
  `501` (this is `httpd_parse.c`, independent of your body buffer). Some clients switch
  to chunked around ~975 bytes. Require `Content-Length`; if a client cannot, offer a small
  incremental edit endpoint instead of adding a chunk decoder.
- Request body **≤ 4 KB**; screen documents ≤ 3 KB; header max 1024, URI max 256.
- **Stream big responses** (`tools/list` was streamed straight from a static string);
  a tool call only allocates its bounded result buffer.
- **`GET /health` should be liveness only**; put detail behind auth.
- Blocking waits (e.g. a long-poll for a human tap) must not occupy the HTTP worker:
  `httpd_req_async_handler_begin()` + short-lived task, with **one waiter at a time** (a
  second gets `503`) and a bounded timeout (e.g. 25 s). Keep clients' HTTP timeout ≥ 30 s.
- Bearer auth gate on every route except explicitly designed public ones; constant-time
  token compare. Never return tokens/secrets in any read path (return `hasToken` only).
- Plain HTTP only, no TLS client or server.

---

## 10. Debugging field manual (symptom → cause → action)

| Symptom | Cause | Action |
|---|---|---|
| No serial output at all | CH340 DTR/RTS combos, `/dev/tty.*`, port-open reset, wrong cable | Both DTR+RTS asserted for logs; use `/dev/cu.*`; wait 2.5 s; data cable; one process only |
| Device not enumerated | charge-only cable, port busy, dual-USB USB-C→USB-C no power | swap cable, close `screen`/flasher tab, USB-A→USB-C |
| Display inits then hangs | display + touch on one SPI bus | two buses: SPI2 display, SPI3 touch |
| Image ~3/4 width + noise band | 240-wide framebuffer on 320 glass | 320×240 landscape everywhere |
| Image mirrored, MADCTL does nothing | MADCTL inert on this panel | software row reverse + x-range remap in flush callback |
| Colours wrong (red → blue) | BGR selected | RGB element order |
| White/blank screen | wrong panel variant (ST7789/ILI9342 vs ILI9341), backlight duty 0, no flush | behaviour + logging identify panel; check GPIO21 LEDC; verify device alive via serial |
| Dark theme washed-out grey | default ILI9341 VCOM/gamma | apply the CYD/Adafruit init table above |
| Tap reboots board | LVGL task stack too small (6 KB) | 10 KB task stack; reproduce with a synthetic tap call |
| Tap lands mirrored / wrong place | extra X flip in touch, bad calibration, boxes from wrong rotation | remove touch flip; log `down raw=… -> …` per tap; calibrate min/max per board |
| Ghost presses / double taps | IRQ polled without debounce / threshold | edge-detect press, debounce, tune threshold |
| GPIO36 pull-up error in log | input-only pad, no internal PU | `pull_up_en = GPIO_PULLUP_DISABLE` |
| Boot loops ~2.6 s with no credentials | lwIP initialised after credential check; server opens socket on missing stack | init netif unconditionally before station/server; refuse server start without lwIP |
| Brownout reset `0xf` | weak USB supply / WiFi + flush peaks | powered 5 V/2 A supply, short cable |
| `dram0_0_seg overflowed` | static DRAM overload (no PSRAM) | measure; switch LVGL to CLIB malloc; shrink buffers/tasks/rows; don't add unbounded allocs |
| `503 insufficient memory (heap guard)` | free heap < 12 KB or block < 6 KB | check heap/freeBlock; retry smaller; don't remove the guard |
| Boot log stops after `renderer ready`, reboots | two ~2 KB structs on 6 KB main task at boot | small accessors instead of whole-struct snapshot |
| Crash/panic on first network call | client call / big local on 6 KB HTTP worker | dedicated 8 KB worker task; capture response via `HTTP_EVENT_ON_DATA` (perform discards body) |
| PPM capture truncates/reboots | `lv_refr_now()` on HTTP worker | run render on its own 14 KB task |
| `501` on POST | chunked request | send `Content-Length`; use incremental edit endpoint |
| Provisioning line ignored | sent within 2.5 s of port open, FIFO overrun, line >1024 B, control byte | resend after settle; 2 ms FIFO poll or UART driver; keep line short |
| Build fails `file truncated` | Docker bind-mount parallel writes on macOS | container volume, copy artifacts out |
| `sdkconfig.defaults` ignored | stale `sdkconfig` | delete before and after copying sources |
| Flash succeeds, old firmware boots | wrong offset / incomplete flash | `0x1000`, `0x8000`, `0x10000` |
| HTTP works but MCP 405 | client using GET SSE | POST-only, stateless; use Streamable HTTP / `mcp-remote` |
| HTTP 401 but `/health` works | missing bearer header / client stripped it | add header on every request |
| Unprovisioned board stuck / network absent | no mDNS, 5 GHz/WPA3-only, channel 12–13, AP isolation | 2.4 GHz WPA2, DHCP reservation + printed IP, check country code |

---

## 11. Verifying changes without guessing (worth copying)

- **Host tests for pure logic** with `clang` and tiny ESP-IDF/FreeRTOS stubs — parsing,
  validation, state machines, mappings, queues. No board, no IDF tree. Keeps the modules
  where bugs are invisible in a diff testable in CI.
- **Host LVGL simulator** compiling the firmware's own UI code against pinned LVGL (9.6.0)
  on the host, rendering fixed fixtures to PNGs and pixel-diffing against references. CI
  gate for visual regressions; 22 fixtures covered rows, themes, modals, sheets.
- **Flush-hook framebuffer capture** for real hardware without a 150 KB framebuffer: wrap
  the flush callback, convert each band RGB565→RGB888, stream a PPM `P6 320×240` over a
  dev-only bearer-gated HTTP route. Used to prove the renderer was correct while the panel
  looked grey. Compile debug routes out of release builds (`CONFIG_..._ENABLE_DEBUG_ENDPOINTS
  =n`, default `n`) — a debug click route can answer prompts or bypass human consent.
- **Synthetic tap replay** (`POST /debug/click {"id":"<row>"}`) replayed a UI action on the
  LVGL task without a human finger — how the stack-overflow reboot was reproduced.
- **Exact copy of a real print/log line** beats a screenshot guess: one `down raw=… -> …`
  line settles touch mapping instantly; an event ring entry without a following screen-set
  line plus a fresh boot signature identifies the stack overflow.
- On hardware, verify: serial heartbeat with uptime/heap/free_block, `/health`, an authed
  read endpoint, and a real end-to-end client action. "It compiles" / "tests pass" is not
  a verdict.

---

## 12. Starting a new CYD project — checklist

1. Decide the board revision: original micro-USB ILI9341 (this guide) vs dual-USB
   CYD2USB (may be ST7789/ILI9342). Test with two asymmetric markers (red left edge,
   green top edge) and ask the human — cheaper than a register sweep. Remove them after.
2. Start from the pin map in §1. Build the display exactly as in §2, including the vendor
   init table, RGB order, mirror flush, 320×240, partial 20-line buffer, LEDC backlight.
3. Add LVGL with `CONFIG_LV_USE_CLIB_MALLOC=y`, `CONFIG_LV_USE_BUILTIN_MALLOC=n`, and a
   10 KB LVGL task stack.
4. Add XPT2046 on SPI3 at 2 MHz with no x mirror; log `down raw=… -> …` for every tap and
   calibrate ranges from real touches.
5. Keep a serial provisioning line + NVS storage design; 2 ms FIFO polling at 115200; one
   line at a time; never echo credential values.
6. Initialise lwIP before the HTTP server and don't fail boot when unprovisioned.
7. Flash: `esptool.py` host-side with `0x1000/0x8000/0x10000` and `--flash-mode dio
   --flash-freq 40m --flash-size 4MB`. Build in an `espressif/idf:release-v6.2` Docker
   volume, deleting `sdkconfig` before and after.
8. If you ship a web flasher: static site + esp-web-tools manifest (offsets above),
   vendored `install-button.js`, HTTPS/localhost, Chromium-only, `new_install_prompt_erase:
   true`; optionally add the Web Serial provisioning form with token generation, resend
   loop, and connection card per §7.
9. Plan for the DRAM budget from the start; keep buffers bounded, guard heavy allocations,
   stream large responses, and verify on the board with live heap numbers.
10. Don't carry over: the cyd4agents screen model/tools, partition sizes if your app is
    larger, or per-board calibration numbers. Do carry over the hardware constants,
    init tables, bus split, mirror flush, DTR/RTS findings, and Sdkconfig choices.
