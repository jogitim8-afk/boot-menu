// Core 1 runs the game and draws; core 0 sends the changed parts of each frame to the screen.
// The touch chip is on the screen's SPI bus, so the task that sends also reads it, between frames.
// Serial (115200): prints speed once a second; b lets the game play itself, r clears the scores.
#include "game_host.h"

#include <Arduino.h>
#include <Preferences.h>

#include <atomic>

#include "config.h"
#include "diff.h"
#include "display.h"
#include "sling.h"

namespace {

using sling::H;
using sling::W;

constexpr int FRAMES = 3;            // one being drawn, one being sent, one on the screen
constexpr uint32_t TICK_US = 16667;  // 60 per second

uint8_t* frames[FRAMES][H];
uint16_t* lines[2];                  // pixels on their way to the screen
uint16_t colours[256];
TaskHandle_t senderTask;
SemaphoreHandle_t senderFree;
volatile int sending = 0;
volatile uint32_t sendUs = 0;
std::atomic<bool> finger{false};
bool readTouch = false;
Preferences store;

[[noreturn]] void fail(const char* why) {
  lcd.fillScreen(TFT_RED);
  lcd.setTextDatum(middle_center);
  lcd.setTextColor(TFT_WHITE, TFT_RED);
  lcd.drawString(why, W / 2, H / 2 - 12);
  lcd.drawString("Press RESET for the menu", W / 2, H / 2 + 12);
  lcd.setBrightness(BRIGHTNESS);
  for (;;) { Serial.println(why); delay(1000); }
}

// A resistive screen flickers, so pressing and letting go each need two readings in a row.
// getTouchRaw() hands the bus to the touch chip and takes it back, so DMA must be finished.
void sampleTouch() {
  static int hits = 0, misses = 0;
  lgfx::touch_point_t point;
  if (lcd.getTouchRaw(&point)) {
    misses = 0;
    if (++hits >= 2) finger = true;
  } else {
    hits = 0;
    if (finger && ++misses >= 2) finger = false;
  }
}

void sender(void*) {
  int flip = 0;
  lcd.startWrite();  // this task owns the bus from here on
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    uint32_t t0 = micros();
    uint8_t** now = frames[sending];
    uint8_t** old = frames[(sending + FRAMES - 1) % FRAMES];
    for (int y = 0; y < H; y += BAND)
      diffBand<W>(now + y, old + y, [&](int x, int w) {
        uint16_t* out = lines[flip];
        flip ^= 1;
        uint16_t* o = out;
        for (int r = 0; r < BAND; r++)
          for (const uint8_t *p = now[y + r] + x, *end = p + w; p < end;) *o++ = colours[*p++];
        lcd.pushImageDMA(x, y, w, BAND, (lgfx::swap565_t*)out);
      });
    lcd.waitDMA();
    sendUs = micros() - t0;
    if (readTouch) sampleTouch();
    xSemaphoreGive(senderFree);
  }
}

void report(uint32_t drawUs, int ticks, bool bot) {
  static uint32_t since = millis(), count = 0, skipped = 0, draw = 0, drawMax = 0, send = 0, sendMax = 0;
  uint32_t s = sendUs;
  count++;
  skipped += ticks - 1;
  draw += drawUs;
  send += s;
  drawMax = max(drawMax, drawUs);
  sendMax = max(sendMax, s);
  if (millis() - since < 1000) return;
  Serial.printf("%s%s score %d: %u fps, %u skipped, draw %u us (max %u), send %u us (max %u), %u bytes free\n",
                sling::playing() ? "playing" : "not playing", bot ? " (bot)" : "", sling::score(), (unsigned)count,
                (unsigned)skipped, (unsigned)(draw / count), (unsigned)drawMax, (unsigned)(send / count),
                (unsigned)sendMax, (unsigned)ESP.getFreeHeap());
  since = millis();
  count = skipped = draw = drawMax = send = sendMax = 0;
}

}  // namespace

void runSling(bool touchWorks) {
  readTouch = touchWorks;

  // Small pieces, because the free memory is not in one block. All zero = colour 0.
  for (auto& frame : frames)
    for (int y = 0; y < H; y += BAND) {
      uint8_t* band = (uint8_t*)heap_caps_calloc(BAND, W, MALLOC_CAP_8BIT);
      if (!band) fail("Sling: out of memory");
      for (int r = 0; r < BAND; r++) frame[y + r] = band + r * W;
    }
  for (auto& line : lines)
    if (!(line = (uint16_t*)heap_caps_malloc(W * BAND * 2, MALLOC_CAP_DMA))) fail("Sling: out of memory");
  for (int i = 0; i < 256; i++) {
    uint32_t c = sling::PALETTE[i];
    uint16_t v = lcd.color565(c >> 16, c >> 8, c);
    colours[i] = v << 8 | v >> 8;
  }
  lcd.fillScreen((uint32_t)sling::PALETTE[0]);  // the screen now matches the empty frames

  sling::Save saved = {};
  store.begin("sling");
  if (store.getBytesLength("save") == sizeof saved) store.getBytes("save", &saved, sizeof saved);
  sling::begin(saved, esp_random());

  senderFree = xSemaphoreCreateBinary();
  if (!senderFree || xTaskCreatePinnedToCore(sender, "sender", 4096, nullptr, 2, &senderTask, 0) != pdPASS)
    fail("Sling: out of memory");
  xSemaphoreGive(senderFree);

  uint32_t next = micros();
  int drawing = 1;
  bool bot = false;
  for (;;) {
    // Wait for the next tick; after a slow frame, catch up so the speed never changes.
    int32_t wait = next - micros();
    if (wait > 2000) delay(wait / 1000 - 1);
    while ((int32_t)(next - micros()) > 0) {}
    int ticks = 0;
    do {
      sling::tick(bot ? sling::botWantsPress() : digitalRead(PIN_BOOT) == LOW || finger);
      next += TICK_US;
    } while (++ticks < 4 && (int32_t)(micros() - next) >= 0);
    if ((int32_t)(micros() - next) > 100000) next = micros();  // after a long stop, don't rush

    uint32_t t0 = micros();
    sling::draw(frames[drawing]);
    uint32_t drawUs = micros() - t0;

    xSemaphoreTake(senderFree, portMAX_DELAY);
    sending = drawing;
    xTaskNotifyGive(senderTask);
    drawing = (drawing + 1) % FRAMES;

    report(drawUs, ticks, bot);
    sling::Save s;
    if (sling::takeSave(s)) store.putBytes("save", &s, sizeof s);
    if (Serial.available()) {
      int key = Serial.read();
      if (key == 'b') {
        bot = !bot;
        Serial.printf("bot %s\n", bot ? "on" : "off");
      }
      if (key == 'r') {
        store.clear();
        sling::begin(sling::Save{}, esp_random());
        Serial.println("scores cleared");
      }
    }
  }
}
