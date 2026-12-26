#pragma once
// Board settings for the ESP32-2432S032R (3.2" IPS ST7789)
#define PIN_BOOT         0         // the BOOT button (pressed = low)
#define BRIGHTNESS       220       // 0-255
#define DD_ROTATION      1         // 1 or 3: flip if upside down
#define DD_PANEL_INVERT  true
#define DD_PANEL_BGR     false
#define DD_SPI_FREQ      40000000
#define DD_TOUCH_OWN_BUS 0
