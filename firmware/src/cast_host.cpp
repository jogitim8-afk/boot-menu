// Core 0 receives and checks the packets, core 1 decodes and shows the pictures. There are two
// picture buffers, so one is filled while the other is shown. Core 1 owns the screen's SPI bus
// and so also reads the touch chip, between the strips of a picture.
// Clawd's films can also come from the memory card (films.cpp): by themselves while no computer
// asks for the screen, or when the computer says which one.
#include "cast_host.h"

#include <Arduino.h>
#include <esp_rom_crc.h>
#include <esp_task_wdt.h>

#include "cast_packet.h"
#include "config.h"
#include "display.h"
#include "films.h"
#include "painter.h"

extern const uint8_t WAITING[] asm("_binary_src_waiting_jpg_start");
extern const uint8_t WAITING_END[] asm("_binary_src_waiting_jpg_end");

namespace {

constexpr uint32_t LOST_MS = 5000, GAP_MS = 200, HOLD_MS = 600, TOUCH_MS = 25;
constexpr size_t RX_BYTES = 16384;

struct Job {
  uint8_t* data;
  uint32_t length;
  uint8_t seq, type;
};
uint8_t* buffers[2];
Painter painter;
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

// BOOT: a tap says "boot" and returns true, holding it leaves.
bool pollButton() {
  static uint32_t since = 0;
  static bool down = false;
  if (digitalRead(PIN_BOOT) == LOW) {
    if (!down) since = millis();
    down = true;
    if (millis() - since < HOLD_MS) return false;
    say("bye");
    for (uint32_t up = millis(); millis() - up < 80; delay(5)) {
      esp_task_wdt_reset();
      if (digitalRead(PIN_BOOT) == LOW) up = millis();
    }
    restart();
  }
  bool tapped = down && millis() - since > 20;
  if (tapped) say("boot");
  down = false;
  return tapped;
}

// Only when the bus is free (no DMA running). A press counts after two hits in a row and ends
// after two misses: the screen is resistive and picks up noise from the display's traffic.
// True when a finger was lifted after a tap.
bool pollTouch() {
  static uint32_t since = 0;
  static int hits = 0, misses = 0, x = 0, y = 0;
  static bool down = false, held = false;
  if (!readTouch || millis() - touchRead < TOUCH_MS) return false;
  uint32_t now = touchRead = millis();
  uint16_t tx, ty;
  if (lcd.getTouch(&tx, &ty)) {
    misses = 0;
    if (!down) {
      if (!hits++) since = now;
      if (hits < 2) return false;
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
      return !held;
    }
  }
  return false;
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
        if (cast::isLarge(parser.type)) {
          Job job = {mine, parser.length, parser.seq, parser.type};
          mine = nullptr;
          xQueueSend(full, &job, portMAX_DELAY);
          continue;  // "ok" comes when it has been shown or done
        }
        if (parser.type == cast::LIGHT) films::light(parser.payload[0]);  // PWM only, not the bus
        say("ok %u 0", parser.seq);
        if (parser.type == cast::EXIT) restart();
      }
    }
    heard = millis();
  }
}

// Between the strips of a picture: a touch can't wait for the whole of it.
void betweenStrips() {
  if (!readTouch || millis() - touchRead < TOUCH_MS) return;
  settleScreen();
  poll();
}

bool show(const uint8_t* jpeg, uint32_t length, const cast::Rect& rect) {
  bool good = painter.show(jpeg, length, rect);
  settleScreen();
  return good;
}

// The name at the end of a packet, which has no zero after it.
const char* nameIn(const Job& job, uint32_t from) {
  static char name[32];
  uint32_t n = job.length > from ? min<uint32_t>(job.length - from, sizeof name - 1) : 0;
  memcpy(name, job.data + from, n);
  name[n] = 0;
  return name;
}

// Null if all went well, or the reason for "bad".
const char* carryOut(const Job& job) {
  if (job.type == cast::IMAGE) {
    films::stop();
    return show(job.data + 8, job.length - 8, cast::rectOf(job.data)) ? nullptr : "jpeg";
  }
  if (!films::begin(painter)) return "memory";
  switch (job.type) {
    case cast::LIST:
      films::findCard();
      films::list(say);
      return nullptr;
    case cast::PLAY: return films::start(nameIn(job, 0)) ? nullptr : "film";
    case cast::DATA: return films::append(job.data, job.length) ? nullptr : "card";
    case cast::FINISH: return films::finish() ? nullptr : "card";
    case cast::CREATE: {
      uint32_t size = 0;
      if (job.length > 4) memcpy(&size, job.data, 4);
      return size && films::create(nameIn(job, 4), size) ? nullptr : "card";
    }
  }
  return "type";
}

// Painted by ~/desktv/tools/waiting.py.
void waitingScreen() {
  films::stop();
  show(WAITING, WAITING_END - WAITING, {0, 0, cast::SCREEN_W, cast::SCREEN_H});
}

// Opened from the tile: Clawd's films from the card, one after another, until a computer answers.
// Without a card the waiting picture stays, and BOOT looks for one again. Otherwise a tap on the
// screen or BOOT brings the next film.
uint32_t waitForComputer(bool touchWorks) {
  uint32_t baud = 0;
  bool ready = films::begin(painter), shows = false, look = true;
  waitingScreen();
  for (uint32_t said = millis() - 1000; !baud;) {
    if (millis() - said >= 1000) {
      said = millis();
      say("cast wanted");
    }
    lastGood = millis();
    bool next = pollButton() | pollTouch(), over = shows && !films::step();
    if (over) say("done %u", (unsigned)films::lateCount());
    if (over && films::cardLost()) {
      shows = false;
      look = true;
      waitingScreen();
    }
    if (look || (next && !shows)) {
      shows = ready && films::findCard() && films::startNext();
      look = false;
    } else if (over || next) {
      shows = films::startNext();
    }
    readTouch = shows && touchWorks;  // the waiting picture has only the button
    if (!shows) delay(5);
    while (!baud && Serial.available())
      if (Serial.read() == '@') readCastCommand(baud);
  }
  films::stop();
  return baud;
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
  shareScreen();
  empty = xQueueCreate(2, sizeof(uint8_t*));
  full = xQueueCreate(2, sizeof(Job));
  if (!painter.begin() || !empty || !full) fail("Desk TV: out of memory");
  for (auto& b : buffers) xQueueSend(empty, &b, 0);

  // A bigger receive buffer can only be set while the port is closed.
  Serial.flush();
  Serial.end();
  if (Serial.setRxBufferSize(RX_BYTES) != RX_BYTES) fail("Desk TV: no serial buffer");
  Serial.begin(115200);
  if (!Serial) fail("Desk TV: out of memory");
  Serial.setRxFIFOFull(64);  // room for late interrupts at high speed
  say("");                   // ends whatever reopening the port may have put on the line

  lcd.startWrite();  // this task owns the bus from here on
  if (!baud) baud = waitForComputer(touchWorks);

  say("cast ok %u films", (unsigned)baud);
  Serial.flush();  // the line must be out before the speed changes
  Serial.updateBaudRate(baud);
  say("");  // ends whatever the speed change may have put on the line
  lcd.fillScreen(TFT_BLACK);
  readTouch = touchWorks;  // not before: the waiting screen has only the button
  lastGood = millis();
  if (xTaskCreatePinnedToCore(receiver, "receiver", 4096, nullptr, 2, nullptr, 0) != pdPASS)
    fail("Desk TV: out of memory");

  painter.between = betweenStrips;
  esp_task_wdt_add(nullptr);  // if this task ever hangs, the board restarts after 5 s
  for (;;) {
    Job job;
    if (xQueueReceive(full, &job, films::playing() ? 0 : pdMS_TO_TICKS(5))) {
      uint32_t t0 = micros();
      const char* problem = carryOut(job);
      if (problem) say("bad %u %s", job.seq, problem);
      else say("ok %u %u", job.seq, (unsigned)(micros() - t0));
      xQueueSend(empty, &job.data, 0);
    }
    if (films::playing() && !films::step()) say("done %u", (unsigned)films::lateCount());
    poll();
  }
}
