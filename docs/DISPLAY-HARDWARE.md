# Display hardware: panel variant, colours, and the wash-out fix

**Board:** ESP32-2432S028R ("CYD"), ESP32-WROOM-32, 4 MB flash, no PSRAM.
**Panel:** ILI9341-class, 320×240 landscape, RGB element order, inversion off.
**Touch:** XPT2046 on its own SPI bus (SPI3).

This note records real bring-up findings so they are not rediscovered. **Verified on hardware** on the
accepted unit. It is the detail behind the panel entries in
[`ARCHITECTURE.md`](ARCHITECTURE.md#display-hardware-bring-up-findings) and
[`DEBUGGING.md`](DEBUGGING.md), and it covers both findings: the washed-out VCOM/gamma and the
LVGL-stack tap reboot.

## Symptom

The UI was legible but the dark theme looked "washed out" — everything carried a grey tint, as if a
translucent grey layer sat over the panel. Layout, colours and orientation were otherwise correct.

The renderer was cleared first: a flush-hook capture of the LVGL frame (see below) showed the true
`#0b0f14` background and `#141b23` rows. The framebuffer was dark and correct, so the issue was in
panel initialisation, not the UI.

## Cause and fix

`esp_lcd_ili9341` (2.1.0) ships a default vendor init table. On this panel, that table leaves the
black level lifted: dark pixels render as mid grey, which reads as a uniform grey wash.

The fix is to pass the classic CYD / Adafruit ILI9341 init values through
`ili9341_vendor_config_t.init_cmds` (see `firmware/main/display/display.c`): power control B/A,
power-on sequence, driver timing, pump ratio, VCOM (`0xC5 3E 28`, `0xC7 86`), frame rate, and the
adjusted positive/negative gamma tables (`0xE0`, `0xE1`). These are the values the board's own
ESPHome model uses, and they restored proper blacks immediately.

**Rule:** when a CYD shows a correct image with lifted blacks, fix the panel init (VCOM/gamma), do
not lighten the theme. Changing the theme would only look right on one board.

## False lead: "it must be an ST7789"

The ESPHome build for this board contains `esp_lcd_panel_st7789.c.obj`. That is not evidence of the
controller: the ESP-IDF `esp_lcd` component compiles every panel driver it offers. The generated
init sequence for this model (`ESP32-2432S028`) is the classic **ILI9341** sequence (`0xEF`, `0xCF`,
`0xED`, `0xE8`, `0xCB`, `0xF7`, `0xEA`, `0xC0`, `0xC1`, `0xC5`, `0xC7`, `0xE0`, `0xE1`, …).

Driving the panel with the ST7789 driver produced portrait, mostly corrupted output with only one
label legible — the expected result when a 320-wide framebuffer is written to a 240-wide GRAM. The
ILI9341 driver with the correct vendor table is the right configuration.

## Other panel facts (unchanged from the prior project)

- **MADCTL is inert on this unit.** Orientation/mirroring cannot be fixed in hardware; the flush
  callback reverses each row and remaps the x-range (`mirror_flush` in `display.c`).
- **RGB element order, not BGR.** With BGR the red marker bar renders blue.
- **No hardware reset pin.** Reset is a software reset command.
- **Touch is on SPI3, display on SPI2.** Sharing one bus hangs the panel mid-init.
- **Touch needs no X mirror.** The display flip is applied to pixels, so LVGL's logical x already
  matches the panel; the raw calibration min/max are the only axis authority.

## How the frame was inspected without a framebuffer

A 320×240 RGB565 frame is 150 KB and the board has no PSRAM, so `lv_snapshot` does not fit. The
firmware wraps the display flush callback; during a capture each flushed band is converted from
LVGL's native little-endian RGB565 to RGB888 and streamed over HTTP.

```
GET /debug/screen.ppm      (bearer token required)
```

The result is a standard PPM (`P6`, 320×240). This is a development aid, not a product feature; it
was what proved the renderer was correct and isolated the fault to panel init. Convert with any
image tool, for example `python3 -c "from PIL import Image; Image.open('/tmp/cyd.ppm').save('/tmp/cyd.png')"`.

## Tap rebooted the board (LVGL task stack)

Tapping **OK** logged the tap event and then reset the board before the ready screen appeared; the
panel flashed back to the welcome screen because the device had rebooted.

Cause: UI tap handlers run on the LVGL task, and the handler builds a `cyd_screen_t` (~2 KB on the
stack) before swapping screens. With the port's 6 KB task stack, that local plus LVGL's event/render
call depth overflowed. The task stack is now **10 KB** (`port_config.task_stack` in `display.c`).

Diagnosis signature: the event history contains the tap (`event seq=… row=ok kind=tap`) but no
`model: screen set` line follows, and the next log line is a fresh boot. `POST /debug/click
{"id":"<row>"}` replays a row action from the LVGL task without a human tap, which is how this was
reproduced and fixed without guesswork.

## Theme presets (M10)

The panel renders one of three runtime presets, chosen by the screen document's `theme` field:
**slate** (default, dark low-glare), **paper** (light cards, indigo accent) and **contrast** (black,
larger type, 44 px rows). The preset changes colours, spacing, the baked font size (20 px values in
slate/paper, 28 px in contrast) and touch targets; it never carries a raw colour or coordinate from an
agent (I2). `screen_set` applies it and persists it with the screen; `screen_get` returns it.

To confirm all three on the glass, post each preset and capture `GET /debug/screen.ppm` — the bytes
differ per preset and label/icons match the simulator references. The offline/unknown placeholder is
an ASCII `-`, not an em dash: the baked Montserrat fonts do not carry that glyph (a documented M10 gap,
not a renderer bug).

## Revision semantics

`rev` is a **state** revision, not a write counter. `row_update`/pollers that write the same value do
not bump it; only a real change (or `screen_set`) does. The heartbeat updating WiFi/heap text every
two seconds must not churn the revision clients use as a cache cursor.
