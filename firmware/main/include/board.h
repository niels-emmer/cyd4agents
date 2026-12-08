// Board map for the ESP32-2432S028R ("CYD"). The only place pins are defined; docs/ARCHITECTURE.md
// documents the same map for humans.
#pragma once

// The glass addresses 320 columns natively: landscape 320x240. Driving it with a 240-wide portrait
// framebuffer is what produced a three-quarters-width image with a stale-GRAM band.
#define BOARD_LCD_H_RES 320
#define BOARD_LCD_V_RES 240

// Display on HSPI (SPI2). The touch controller has its own bus — sharing these hangs the panel.
#define BOARD_LCD_SCLK_GPIO 14
#define BOARD_LCD_MOSI_GPIO 13
#define BOARD_LCD_MISO_GPIO 12
#define BOARD_LCD_CS_GPIO 15
#define BOARD_LCD_DC_GPIO 2
#define BOARD_LCD_BL_GPIO 21
#define BOARD_LCD_PCLK_HZ (40 * 1000 * 1000)

// Touch on VSPI (SPI3). MISO is input-only on this board; the SD card shares the bus and stays unused.
#define BOARD_TOUCH_SCLK_GPIO 25
#define BOARD_TOUCH_MOSI_GPIO 32
#define BOARD_TOUCH_MISO_GPIO 39
#define BOARD_TOUCH_CS_GPIO 33
#define BOARD_TOUCH_IRQ_GPIO 36
#define BOARD_TOUCH_PCLK_HZ (2 * 1000 * 1000)

// RGB status LED, active low.
#define BOARD_LED_R_GPIO 4
#define BOARD_LED_G_GPIO 16
#define BOARD_LED_B_GPIO 17

#define BOARD_LDR_GPIO 34
#define BOARD_SPEAKER_GPIO 26

// Partial draw buffer: 20 lines of 320-wide RGB565 = 12,800 bytes, inside the I1 bound (<= 15 KB).
#define BOARD_LCD_BUF_LINES 20
#define BOARD_LCD_BUF_BYTES (BOARD_LCD_H_RES * BOARD_LCD_BUF_LINES * 2)
_Static_assert(BOARD_LCD_BUF_BYTES <= 15 * 1024, "draw buffer exceeds the I1 bound");

#define CYD_FW_VERSION "0.2.7"
