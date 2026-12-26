#pragma once
// ESP32-2432S032R: ST7789 240x320 IPS panel + XPT2046 resistive touch (LovyanGFX).
#define LGFX_USE_V1
#include <LovyanGFX.hpp>

#include "config.h"

class LGFX : public lgfx::LGFX_Device {
  lgfx::Panel_ST7789 panel_;
  lgfx::Bus_SPI bus_;
  lgfx::Light_PWM light_;
  lgfx::Touch_XPT2046 touch_;

 public:
  LGFX() {
    auto bus = bus_.config();
    bus.spi_host = HSPI_HOST;
    bus.spi_mode = 0;
    bus.freq_write = DD_SPI_FREQ;
    bus.freq_read = 16000000;
    bus.spi_3wire = false;
    bus.use_lock = true;
    bus.dma_channel = SPI_DMA_CH_AUTO;
    bus.pin_sclk = 14;
    bus.pin_mosi = 13;
    bus.pin_miso = 12;
    bus.pin_dc = 2;
    bus_.config(bus);
    panel_.setBus(&bus_);

    auto panel = panel_.config();
    panel.pin_cs = 15;
    panel.pin_rst = -1;
    panel.pin_busy = -1;
    panel.panel_width = 240;
    panel.panel_height = 320;
    panel.readable = false;
    panel.invert = DD_PANEL_INVERT;
    panel.rgb_order = DD_PANEL_BGR;
    panel.bus_shared = !DD_TOUCH_OWN_BUS;
    panel_.config(panel);

    auto light = light_.config();
    light.pin_bl = 27;
    light.invert = false;
    light.freq = 12000;
    light.pwm_channel = 7;
    light_.config(light);
    panel_.setLight(&light_);

    auto touch = touch_.config();
    touch.x_min = 300;
    touch.x_max = 3900;
    touch.y_min = 200;
    touch.y_max = 3700;
    touch.pin_int = 36;
    touch.pin_cs = 33;
    touch.freq = 1000000;
#if DD_TOUCH_OWN_BUS
    touch.spi_host = VSPI_HOST;
    touch.bus_shared = false;
    touch.pin_sclk = 25;
    touch.pin_mosi = 32;
    touch.pin_miso = 39;
#else
    touch.spi_host = HSPI_HOST;
    touch.bus_shared = true;
    touch.pin_sclk = 14;
    touch.pin_mosi = 13;
    touch.pin_miso = 12;
#endif
    touch_.config(touch);
    panel_.setTouch(&touch_);

    setPanel(&panel_);
  }
};

extern LGFX lcd;
