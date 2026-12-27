// Core 0 receives and checks the packets, core 1 decodes and shows the pictures. There are two
// picture buffers, so one is filled while the other is shown. Core 1 owns the screen's SPI bus
// and so also reads the touch chip, between the strips of a picture.
#include "cast_host.h"

#include <Arduino.h>
#include <esp_rom_crc.h>
#include <esp_task_wdt.h>
#include <lgfx/utility/lgfx_tjpgd.h>

#include "cast_packet.h"
#include "config.h"
#include "display.h"

extern "C" {  // jpeg_decoder.c
JRESULT cast_jd_prepare(lgfxJdec*, uint32_t (*)(void*, uint8_t*, uint32_t), void*, uint_fast16_t, void*);
JRESULT cast_jd_decomp(lgfxJdec*, uint32_t (*)(void*, void*, JRECT*), uint_fast8_t);
}
extern const uint8_t WAITING[] asm("_binary_src_waiting_jpg_start");
extern const uint8_t WAITING_END[] asm("_binary_src_waiting_jpg_end");

namespace {

constexpr uint32_t LOST_MS = 5000, GAP_MS = 200, HOLD_MS = 600, TOUCH_MS = 25;
constexpr size_t RX_BYTES = 16384, POOL = 3900;
constexpr int STRIP = 16;  // the tallest block the decoder makes
constexpr uint8_t DITHER[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};

struct Job {
  uint8_t* data;
  uint32_t length;
  uint8_t seq;
};
uint8_t* buffers[2];
uint16_t* strips[2];  // pixels on their way to the screen
uint8_t* pool;        // the decoder's working memory
QueueHandle_t empty, full;
volatile uint32_t lastGood = 0;
uint32_t touchRead = 0;  // when the touch chip was last asked
bool readTouch = false;

// One write per line: the serial driver locks each write, so lines from the two cores never mix.
void say(const char* format, ...) {
  char line[64];
  va_list args;
  va_start(args, format);
  int n = vsnprintf(line, sizeof line - 1, format, args);
  va_end(args);
  n = min(n, (int)sizeof line - 2);
  line[n++] = '\n';
  Serial.write((const uint8_t*)line, n);
}

[[noreturn]] void restart() {
  Serial.flush();
  ESP.restart();
  for (;;) {}
}

[[noreturn]] void fail(const char* why) {
  lcd.fillScreen(TFT_RED);
  lcd.setTextDatum(middle_center);
  lcd.setFont(&lgfx::fonts::Font2);
  lcd.setTextColor(TFT_WHITE, TFT_RED);
  lcd.drawString(why, cast::SCREEN_W / 2, cast::SCREEN_H / 2);
  lcd.setBrightness(BRIGHTNESS);
  say("%s", why);
  delay(4000);
  restart();
}

// The ROM's crc32_le inverts the value going in and coming out, so starting from 0 it gives
// zlib's crc32. runCast checks this against the known crc of "123456789", 0xCBF43926.
uint32_t crc32(const uint8_t* data, uint32_t length) { return esp_rom_crc32_le(0, data, length); }

// BOOT: a tap says "boot", holding it leaves.
void pollButton() {
  static uint32_t since = 0;
  static bool down = false;
  if (digitalRead(PIN_BOOT) == LOW) {
    if (!down) since = millis();
    down = true;
    if (millis() - since < HOLD_MS) return;
    say("bye");
    for (uint32_t up = millis(); millis() - up < 80; delay(5)) {
      esp_task_wdt_reset();
      if (digitalRead(PIN_BOOT) == LOW) up = millis();
    }
    restart();
  }
  if (down && millis() - since > 20) say("boot");
  down = false;
}

// Only when the bus is free (no DMA running). A press counts after two hits in a row and ends
// after two misses: the screen is resistive and picks up noise from the display's traffic.
void pollTouch() {
  static uint32_t since = 0;
  static int hits = 0, misses = 0, x = 0, y = 0;
  static bool down = false, held = false;
  if (!readTouch || millis() - touchRead < TOUCH_MS) return;
  uint32_t now = touchRead = millis();
  uint16_t tx, ty;
  if (lcd.getTouch(&tx, &ty)) {
    misses = 0;
    if (!down) {
      if (!hits++) since = now;
      if (hits < 2) return;
      down = true;
      held = false;
      x = constrain((int16_t)tx, 0, cast::SCREEN_W - 1);
      y = constrain((int16_t)ty, 0, cast::SCREEN_H - 1);
    }
    if (!held && now - since >= HOLD_MS) {
      held = true;
      say("hold %d %d", x, y);
    }
  } else {
    hits = 0;
    if (down && ++misses >= 2) {
      down = false;
      if (!held) say("tap %d %d", x, y);
    }
  }
}

void poll() {
  pollButton();
  pollTouch();
  esp_task_wdt_reset();
  uint32_t last = lastGood;  // read first: the other core may set it after millis() was taken
  if (millis() - last > LOST_MS) restart();
}

// Core 0.
void receiver(void*) {
  static uint8_t chunk[1024];
  static cast::Parser parser(crc32);
  uint8_t* mine = nullptr;
  uint32_t heard = millis();
  for (;;) {
    int n = Serial.available();
    if (n <= 0) {
      uint8_t about;
      if (millis() - heard > GAP_MS && parser.gap(about)) say("bad %u %s", about, parser.reason);
      vTaskDelay(1);
      continue;
    }
    n = Serial.read(chunk, min((size_t)n, sizeof chunk));
    for (int at = 0; at < n;) {
      cast::Event event;
      at += parser.feed(chunk + at, n - at, event);
      if (event == cast::Event::NEED_BUFFER) {
        if (!mine) xQueueReceive(empty, &mine, portMAX_DELAY);
        parser.giveBuffer(mine);
        continue;
      }
      if (event != cast::Event::NONE) parser.skipped = 0;
      if (event == cast::Event::BAD) {
        say("bad %u %s", parser.seq, parser.reason);
      } else if (event == cast::Event::PACKET) {
        lastGood = millis();
        if (parser.type == cast::IMAGE) {
          Job job = {mine, parser.length, parser.seq};
          mine = nullptr;
          xQueueSend(full, &job, portMAX_DELAY);
          continue;  // "ok" comes when it has been shown
        }
        if (parser.type == cast::LIGHT) lcd.setBrightness(parser.payload[0]);  // PWM only, not the bus
        say("ok %u 0", parser.seq);
        if (parser.type == cast::EXIT) restart();
      }
    }
    heard = millis();
  }
}

struct Picture {
  const uint8_t* data;
  uint32_t left;
  cast::Rect rect;
  int flip;
};

uint32_t jpegRead(void* device, uint8_t* to, uint32_t n) {
  Picture& p = *(Picture*)device;
  n = min(n, p.left);
  if (to) memcpy(to, p.data, n);
  p.data += n;
  p.left -= n;
  return n;
}

// The decoder hands over blocks left to right. A whole strip goes out by DMA while the next
// one is decoded.
uint32_t jpegWrite(void* device, void* bitmap, JRECT* block) {
  Picture& p = *(Picture*)device;
  const uint8_t* rgb = (const uint8_t*)bitmap;
  int w = block->right - block->left + 1, h = block->bottom - block->top + 1;
  for (int r = 0; r < h; r++) {
    uint16_t* out = strips[p.flip] + r * p.rect.w + block->left;
    const uint8_t* dots = DITHER[(p.rect.y + block->top + r) & 3];
    int x = p.rect.x + block->left;
    for (int i = 0; i < w; i++, rgb += 3) {
      // The screen has only 32 or 64 steps of each colour: a fine pattern hides the edges.
      int add = dots[(x + i) & 3];
      int red = min(rgb[0] + (add >> 1), 255), green = min(rgb[1] + (add >> 2), 255);
      int blue = min(rgb[2] + (add >> 1), 255);
      out[i] = (red & 0xF8) | (green >> 5) | (green & 0x1C) << 11 | (blue & 0xF8) << 5;  // RGB565, bytes swapped
    }
  }
  if (block->right + 1 == p.rect.w) {
    lcd.pushImageDMA(p.rect.x, p.rect.y + block->top, p.rect.w, h, (lgfx::swap565_t*)strips[p.flip]);
    p.flip ^= 1;
    if (readTouch && millis() - touchRead >= TOUCH_MS) {
      lcd.waitDMA();
      poll();
    }
  }
  return 1;
}

// This is the decoder behind LovyanGFX's drawJpg, used directly because drawJpg can't send
// by DMA while it decodes.
bool show(Picture p) {
  lgfxJdec jpeg;
  bool good = cast_jd_prepare(&jpeg, jpegRead, pool, POOL, &p) == JDR_OK && jpeg.width == p.rect.w &&
              jpeg.height == p.rect.h && cast_jd_decomp(&jpeg, jpegWrite, 0) == JDR_OK;
  lcd.waitDMA();
  return good;
}

// Painted by ~/desktv/tools/waiting.py.
void waitingScreen() {
  lcd.startWrite();
  show({WAITING, (uint32_t)(WAITING_END - WAITING), {0, 0, cast::SCREEN_W, cast::SCREEN_H}, 0});
  lcd.endWrite();
}

}  // namespace

bool readCastCommand(uint32_t& baud) {
  char line[33];
  size_t n = 0;
  bool tooLong = false;
  // The whole line is taken here, so none of it can be mistaken for a tile's key.
  for (uint32_t start = millis(); millis() - start < 300;) {
    int c = Serial.read();
    if (c < 0) { delay(1); continue; }
    if (c == '\n') {
      line[n] = 0;
      if (tooLong || !cast::parseCast(line, baud)) return false;
      if (!baud) say("cast no");
      return baud;
    }
    if (c == '\r') continue;
    if (n < sizeof line - 1) line[n++] = c;
    else tooLong = true;
  }
  return false;
}

void runCast(uint32_t baud, bool touchWorks) {
  if (esp_rom_crc32_le(0, (const uint8_t*)"123456789", 9) != 0xCBF43926) fail("Desk TV: wrong crc32");

  for (auto& b : buffers)
    if (!(b = (uint8_t*)heap_caps_malloc(cast::MAX_PAYLOAD, MALLOC_CAP_8BIT))) fail("Desk TV: out of memory");
  for (auto& s : strips)
    if (!(s = (uint16_t*)heap_caps_malloc(cast::SCREEN_W * STRIP * 2, MALLOC_CAP_DMA))) fail("Desk TV: out of memory");
  pool = (uint8_t*)malloc(POOL);
  empty = xQueueCreate(2, sizeof(uint8_t*));
  full = xQueueCreate(2, sizeof(Job));
  if (!pool || !empty || !full) fail("Desk TV: out of memory");
  for (auto& b : buffers) xQueueSend(empty, &b, 0);

  // A bigger receive buffer can only be set while the port is closed.
  Serial.flush();
  Serial.end();
  if (Serial.setRxBufferSize(RX_BYTES) != RX_BYTES) fail("Desk TV: no serial buffer");
  Serial.begin(115200);
  if (!Serial) fail("Desk TV: out of memory");
  Serial.setRxFIFOFull(64);  // room for late interrupts at high speed
  say("");                   // ends whatever reopening the port may have put on the line

  if (!baud) {
    waitingScreen();
    for (uint32_t said = millis() - 1000; !baud; delay(5)) {
      if (millis() - said >= 1000) {
        said = millis();
        say("cast wanted");
      }
      lastGood = millis();
      pollButton();
      while (!baud && Serial.available())
        if (Serial.read() == '@') readCastCommand(baud);
    }
  }

  say("cast ok %u", (unsigned)baud);
  Serial.flush();  // the line must be out before the speed changes
  Serial.updateBaudRate(baud);
  say("");  // ends whatever the speed change may have put on the line
  lcd.fillScreen(TFT_BLACK);
  readTouch = touchWorks;  // not before: the waiting screen has only the button
  lastGood = millis();
  if (xTaskCreatePinnedToCore(receiver, "receiver", 4096, nullptr, 2, nullptr, 0) != pdPASS)
    fail("Desk TV: out of memory");

  lcd.startWrite();  // this task owns the bus from here on
  esp_task_wdt_add(nullptr);  // if this task ever hangs, the board restarts after 5 s
  for (;;) {
    Job job;
    if (xQueueReceive(full, &job, pdMS_TO_TICKS(5))) {
      uint32_t t0 = micros();
      if (show({job.data + 8, job.length - 8, cast::rectOf(job.data), 0})) say("ok %u %u", job.seq, (unsigned)(micros() - t0));
      else say("bad %u jpeg", job.seq);
      xQueueSend(empty, &job.data, 0);
    }
    poll();
  }
}
