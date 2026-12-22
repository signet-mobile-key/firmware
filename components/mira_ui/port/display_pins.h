#pragma once

/* GC9A01 wiring for the AYWHP/XD048 ESP32-S3 SuperMini enclosure build.
 * These pins follow the proposed README wiring and have not been checked on
 * real hardware yet. Change only this header if the wiring differs. */
#define MIRA_PIN_LCD_SCL 12
#define MIRA_PIN_LCD_SDA 11
#define MIRA_PIN_LCD_DC 9
#define MIRA_PIN_LCD_CS 10
#define MIRA_PIN_LCD_RST 8

#define MIRA_LCD_SPI_HOST SPI2_HOST
#define MIRA_LCD_PCLK_HZ 40000000
#define MIRA_LCD_STRIP_LINES 16

/* Panel orientation/colour options: adjust here after a hardware bring-up. */
#define MIRA_LCD_INVERT_COLOR 1
#define MIRA_LCD_MIRROR_X 0
#define MIRA_LCD_MIRROR_Y 0
#define MIRA_LCD_SWAP_XY 0
