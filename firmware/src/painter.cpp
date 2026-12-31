#include "painter.h"

#include <Arduino.h>
#include <lgfx/utility/lgfx_tjpgd.h>

#include "display.h"

extern "C" {  // jpeg_decoder.c
JRESULT cast_jd_prepare(lgfxJdec*, uint32_t (*)(void*, uint8_t*, uint32_t), void*, uint_fast16_t, void*);
JRESULT cast_jd_decomp(lgfxJdec*, uint32_t (*)(void*, void*, JRECT*), uint_fast8_t);
}

namespace {
constexpr size_t POOL = 3900;
constexpr int STRIP = 16;  // the tallest block the decoder makes
constexpr uint8_t DITHER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
SemaphoreHandle_t bus = nullptr;
}  // namespace

void shareScreen() {
  if (!bus) bus = xSemaphoreCreateMutex();
}

void settleScreen() {
  xSemaphoreTake(bus, portMAX_DELAY);
  lcd.waitDMA();
  xSemaphoreGive(bus);
}

struct PainterAccess {
  static uint32_t read(void* device, uint8_t* to, uint32_t n) {
    Painter& p = *(Painter*)device;
    n = min(n, p.left_);
    if (to) memcpy(to, p.data_, n);
    p.data_ += n;
    p.left_ -= n;
    return n;
  }

  // The decoder hands over blocks left to right. A whole strip goes out by DMA while the next
  // one is decoded.
  static uint32_t write(void* device, void* bitmap, JRECT* block) {
    Painter& p = *(Painter*)device;
    const cast::Rect& rect = p.rect_;
    const uint8_t* rgb = (const uint8_t*)bitmap;
    int w = block->right - block->left + 1, h = block->bottom - block->top + 1;
    for (int r = 0; r < h; r++) {
      uint16_t* out = p.strips_[p.flip_] + r * rect.w + block->left;
      const uint8_t* dots = DITHER[(rect.y + block->top + r) & 3];
      int x = rect.x + block->left;
      for (int i = 0; i < w; i++, rgb += 3) {
        // The screen has only 32 or 64 steps of each colour: a fine pattern hides the edges.
        int add = dots[(x + i) & 3];
        int red = min(rgb[0] + (add >> 1), 255), green = min(rgb[1] + (add >> 2), 255);
        int blue = min(rgb[2] + (add >> 1), 255);
        out[i] = (red & 0xF8) | (green >> 5) | (green & 0x1C) << 11 | (blue & 0xF8) << 5;  // RGB565, bytes swapped
      }
    }
    if (block->right + 1 == rect.w) {
      xSemaphoreTake(bus, portMAX_DELAY);
      // Waits for the strip before this one, so its buffer is free again.
      lcd.pushImageDMA(rect.x, rect.y + block->top, rect.w, h, (lgfx::swap565_t*)p.strips_[p.flip_]);
      xSemaphoreGive(bus);
      p.flip_ ^= 1;
      if (p.between) p.between();
    }
    return 1;
  }
};

bool Painter::begin() {
  for (auto& s : strips_)
    if (!s && !(s = (uint16_t*)heap_caps_malloc(cast::SCREEN_W * STRIP * 2, MALLOC_CAP_DMA))) return false;
  if (!pool_) pool_ = (uint8_t*)malloc(POOL);
  return pool_ && bus;
}

// This is the decoder behind LovyanGFX's drawJpg, used directly because drawJpg can't send
// by DMA while it decodes.
bool Painter::show(const uint8_t* jpeg, uint32_t length, const cast::Rect& rect) {
  data_ = jpeg;
  left_ = length;
  rect_ = rect;
  lgfxJdec decoder;
  return cast_jd_prepare(&decoder, PainterAccess::read, pool_, POOL, this) == JDR_OK && decoder.width == rect.w &&
         decoder.height == rect.h && cast_jd_decomp(&decoder, PainterAccess::write, 0) == JDR_OK;
}
