// Decodes a JPEG straight to the screen. Each core has a Painter of its own, so that two parts of
// a picture can be decoded at the same time; they take turns on the screen's bus.
#pragma once
#include <stdint.h>

#include "cast_packet.h"

class Painter {
 public:
  bool begin();  // false: out of memory
  // The JPEG must be exactly as large as the rectangle. When this returns, the last strip may still
  // be on its way: call settleScreen() before anything else uses the bus.
  bool show(const uint8_t* jpeg, uint32_t length, const cast::Rect& rect);

  void (*between)() = nullptr;  // called between strips, for what can't wait for the whole picture

 private:
  friend struct PainterAccess;

  uint16_t* strips_[2] = {};  // pixels on their way to the screen
  uint8_t* pool_ = nullptr;   // the decoder's working memory
  int flip_ = 0;
  const uint8_t* data_ = nullptr;
  uint32_t left_ = 0;
  cast::Rect rect_ = {};
};

// Before the first show(): the caller must have called lcd.startWrite() and own the bus.
void shareScreen();
void settleScreen();
