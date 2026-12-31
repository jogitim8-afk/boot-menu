// Start-up menu: pick which program the board runs. RESET always comes back here,
// because every program points the board back at the menu when it starts.
// Touch a tile, or use the BOOT button: tap = next, hold = open. Serial (115200): 1-6 opens a tile,
// "@cast <baud>" starts Desk TV. Sling and Desk TV are not slots of their own but part of
// this program (game_host.cpp, cast_host.cpp).
#include <Arduino.h>
#include <Preferences.h>
#include <esp_ota_ops.h>
#include <esp_system.h>

#include "art.h"
#include "cast_host.h"
#include "config.h"
#include "display.h"
#include "game_host.h"

LGFX lcd;

constexpr uint32_t HOLD_MS = 600, BAR_FROM_MS = 150, TAP_MS = 20;
constexpr int TOUCH_HITS = 4;  // about 40 ms
constexpr uint32_t ALONE_MS = 10000;

extern const uint8_t ART[] asm("_binary_src_art_bin_start");  // one palette number per pixel, see art.h
static Preferences store;
static int chosen = 0;
static bool calibrated = false;  // touch
static bool untouched = true;    // since the power came on

static void picture(int x, int y, int w, int h, uint32_t at) {
  uint16_t line[320];
  lcd.startWrite();
  for (int r = 0; r < h; r++) {
    for (int i = 0; i < w; i++) line[i] = ART_COLOURS[ART[at + r * w + i]];
    lcd.pushImage(x, y + r, w, 1, (const lgfx::swap565_t*)line);
  }
  lcd.endWrite();
}

static void drawTile(int i, bool lit) {
  const Tile& t = TILES[i];
  picture(t.x, t.y, t.w, TILE_H, lit ? t.lit : t.plain);
}

static void choose(int i) {
  if (i == chosen) return;
  drawTile(chosen, false);
  chosen = i;
  drawTile(chosen, true);
}

static void drawBar(uint32_t ms) {
  const Tile& t = TILES[chosen];
  lcd.fillRect(t.x + 10, t.y + TILE_H - 6, min(ms, HOLD_MS) * (t.w - 20) / HOLD_MS, 3, TFT_WHITE);
}

static int touched() {
  uint16_t x, y;
  if (!lcd.getTouch(&x, &y)) return -1;
  for (int i = 0; i < COUNT; i++)
    if (x >= TILES[i].x0 && x < TILES[i].x1 && y >= TILES[i].y0 && y < TILES[i].y1) return i;
  return COUNT;  // touched, but not on a tile
}

static void open() {
  drawBar(HOLD_MS);
  // Wait until BOOT has been let go for a moment, so the program doesn't see this press.
  for (uint32_t since = millis(); millis() - since < 80; delay(5))
    if (digitalRead(PIN_BOOT) == LOW) since = millis();
  if (chosen == SLING) {
    store.putUChar("last", chosen);
    Serial.println("opening sling");
    runSling(lcd.touch() != nullptr);
  }
  if (chosen == DESKTV) {
    store.putUChar("last", chosen);
    Serial.println("opening desktv");
    runCast(0, lcd.touch() != nullptr);
  }
  const esp_partition_t* app = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, TILES[chosen].name);
  if (app && esp_ota_set_boot_partition(app) == ESP_OK) {
    store.putUChar("last", chosen);
    lcd.fillScreen(TFT_BLACK);
    Serial.printf("opening %s\n", TILES[chosen].name);
    Serial.flush();
    ESP.restart();
  }
  lcd.setTextDatum(middle_center);
  lcd.setTextColor(TFT_WHITE, TFT_RED);
  lcd.drawString("  Not installed  ", TILES[chosen].x + TILES[chosen].w / 2, TILES[chosen].y + TILE_H / 2);
  delay(1500);
  drawTile(chosen, true);
}

// Finger down lights a tile, sliding changes it, letting go opens it.
// The panel can report a touch that isn't there, so it must last a few readings to count.
static void handleTouch() {
  int last = touched();
  if (last < 0) return;
  int hits = 1;
  for (int misses = 0; misses < 3; delay(10)) {
    // Something lying on the screen must not lock out BOOT or the computer.
    if (digitalRead(PIN_BOOT) == LOW || Serial.available()) return;
    int now = touched();
    if (now < 0) { misses++; continue; }
    misses = 0;
    last = now;
    if (++hits >= TOUCH_HITS && now < COUNT) choose(now);
  }
  if (hits >= TOUCH_HITS) untouched = false;
  if (hits >= TOUCH_HITS && last < COUNT) open();
}

static void handleButton() {
  if (digitalRead(PIN_BOOT) == HIGH) return;
  untouched = false;
  uint32_t start = millis(), held = 0;
  while (digitalRead(PIN_BOOT) == LOW) {
    held = millis() - start;
    if (held >= HOLD_MS) return open();
    if (held > BAR_FROM_MS) drawBar(held);
    delay(10);
  }
  if (held > TAP_MS) {
    drawTile(chosen, true);  // clears a half-filled bar
    choose((chosen + 1) % COUNT);
  }
  delay(30);
}

// A key counts only when it comes alone: the end of a broken-off picture can hold any byte.
static void handleSerial() {
  int key = Serial.read(), n = key - '1';
  uint32_t baud;
  if (key == '@') {
    if (readCastCommand(baud)) runCast(baud, lcd.touch() != nullptr);
    return;
  }
  bool alone = true;
  for (uint32_t heard = millis(); millis() - heard < 30; delay(1))
    while (Serial.available()) {
      if (Serial.peek() == '@') return;  // may be a command: looked at next time round
      Serial.read();
      alone = false;
      heard = millis();
    }
  if (alone && n >= 0 && n < COUNT) { choose(n); open(); }
}

static void sayReady() {
  Serial.printf("menu ready, chosen %s, touch %s, reset %d, cast 1\n", TILES[chosen].name,
                calibrated ? "calibrated" : "not calibrated", (int)esp_reset_reason());  // 3 = by itself, 4-7 = crash, 9 = low power
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BOOT, INPUT_PULLUP);
  lcd.init();
  lcd.setRotation(DD_ROTATION);
  Preferences touch;  // the touch calibration made in DeskDash
  uint16_t cal[8];
  calibrated = touch.begin("touch", true) && touch.getBytesLength("cal") == sizeof cal;
  if (calibrated) {
    touch.getBytes("cal", cal, sizeof cal);
    lcd.setTouchCalibrate(cal);
  }
  store.begin("bootmenu");
  chosen = store.getUChar("last", 0) % COUNT;
  lcd.fillScreen(TFT_BLACK);
  picture(0, 0, 320, TITLE_H, TITLE_AT);
  picture(0, HINT_Y, 320, HINT_H, HINT_AT);
  for (int i = 0; i < COUNT; i++) drawTile(i, i == chosen);
  lcd.setBrightness(BRIGHTNESS);
  sayReady();
}

void loop() {
  static uint32_t said = millis();
  if (esp_reset_reason() > ESP_RST_SW && millis() < 10000 && millis() - said >= 1000) {
    said = millis();
    sayReady();  // after a crash the computer may still listen at Desk TV's speed
  }
  handleTouch();
  handleButton();
  if (Serial.available()) handleSerial();
  // On a charger nobody opens a tile: if Desk TV was the last one, it comes back by itself.
  if (untouched && chosen == DESKTV && esp_reset_reason() == ESP_RST_POWERON && millis() > ALONE_MS) open();
  delay(5);
}
