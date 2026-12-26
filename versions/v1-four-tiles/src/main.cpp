// Start-up menu: pick which program the board runs. RESET always comes back here,
// because every program points the board back at the menu when it starts.
// Touch a tile, or use the BOOT button: tap = next, hold = open. Serial (115200): 1-4 opens a tile.
#include <Arduino.h>
#include <Preferences.h>
#include <esp_ota_ops.h>

#include "config.h"
#include "display.h"

LGFX lcd;

// Same order as the tiles in tools/make_art.py; the names are the slots in partitions.csv.
static const char* const APPS[] = {"deskdash", "bootdash", "slipup", "card"};
constexpr int COUNT = 4;

// Layout (tools/make_art.py uses the same numbers).
constexpr int TILE_W = 148, TILE_H = 78, TITLE_H = 42, HINT_Y = 206, HINT_H = 34;
constexpr int tileX(int i) { return 8 + i % 2 * 156; }
constexpr int tileY(int i) { return 42 + i / 2 * 84; }

constexpr uint32_t HOLD_MS = 600, BAR_FROM_MS = 150, TAP_MS = 20;

extern const uint8_t ART[] asm("_binary_src_art_bin_start");  // title, hint, 4 plain tiles, 4 chosen tiles
static Preferences store;
static int chosen = 0;

static void picture(int x, int y, int w, int h, size_t pixel) {
  lcd.pushImage(x, y, w, h, (const lgfx::swap565_t*)(ART + pixel * 2));
}

static void drawTile(int i, bool lit) {
  constexpr size_t tiles = 320 * (TITLE_H + HINT_H);
  picture(tileX(i), tileY(i), TILE_W, TILE_H, tiles + (i + (lit ? COUNT : 0)) * TILE_W * TILE_H);
}

static void choose(int i) {
  if (i == chosen) return;
  drawTile(chosen, false);
  chosen = i;
  drawTile(chosen, true);
}

static void drawBar(uint32_t ms) {
  lcd.fillRect(tileX(chosen) + 10, tileY(chosen) + TILE_H - 9, min(ms, HOLD_MS) * (TILE_W - 20) / HOLD_MS, 4, TFT_WHITE);
}

static int touched() {
  uint16_t x, y;
  if (!lcd.getTouch(&x, &y)) return -1;
  for (int i = 0; i < COUNT; i++)
    if (x >= tileX(i) && x < tileX(i) + TILE_W && y >= tileY(i) && y < tileY(i) + TILE_H) return i;
  return COUNT;  // touched, but not on a tile
}

static void open() {
  drawBar(HOLD_MS);
  // Wait until BOOT has been let go for a moment, so the program doesn't see this press.
  for (uint32_t since = millis(); millis() - since < 80; delay(5))
    if (digitalRead(PIN_BOOT) == LOW) since = millis();
  const esp_partition_t* app = esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, APPS[chosen]);
  if (app && esp_ota_set_boot_partition(app) == ESP_OK) {
    store.putUChar("last", chosen);
    lcd.fillScreen(TFT_BLACK);
    Serial.printf("opening %s\n", APPS[chosen]);
    Serial.flush();
    ESP.restart();
  }
  lcd.setTextDatum(middle_center);
  lcd.setTextColor(TFT_WHITE, TFT_RED);
  lcd.drawString("  Not installed  ", tileX(chosen) + TILE_W / 2, tileY(chosen) + TILE_H / 2);
  delay(1500);
  drawTile(chosen, true);
}

// Finger down lights a tile, sliding changes it, letting go opens it.
static void handleTouch() {
  int last = touched();
  if (last < 0) return;
  for (int misses = 0; misses < 3; delay(10)) {
    int now = touched();
    if (now < 0) { misses++; continue; }
    misses = 0;
    last = now;
    if (now < COUNT) choose(now);
  }
  if (last < COUNT) { choose(last); open(); }
}

static void handleButton() {
  if (digitalRead(PIN_BOOT) == HIGH) return;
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

void setup() {
  Serial.begin(115200);
  pinMode(PIN_BOOT, INPUT_PULLUP);
  lcd.init();
  lcd.setRotation(DD_ROTATION);
  Preferences touch;  // the touch calibration made in DeskDash
  uint16_t cal[8];
  bool calibrated = touch.begin("touch", true) && touch.getBytesLength("cal") == sizeof cal;
  if (calibrated) {
    touch.getBytes("cal", cal, sizeof cal);
    lcd.setTouchCalibrate(cal);
  }
  store.begin("bootmenu");
  chosen = store.getUChar("last", 0) % COUNT;
  lcd.fillScreen(TFT_BLACK);
  picture(0, 0, 320, TITLE_H, 0);
  picture(0, HINT_Y, 320, HINT_H, 320 * TITLE_H);
  for (int i = 0; i < COUNT; i++) drawTile(i, i == chosen);
  lcd.setBrightness(BRIGHTNESS);
  Serial.printf("menu ready, chosen %s, touch %s\n", APPS[chosen], calibrated ? "calibrated" : "not calibrated");
}

void loop() {
  handleTouch();
  handleButton();
  if (Serial.available()) {
    int n = Serial.read() - '1';
    if (n >= 0 && n < COUNT) { choose(n); open(); }
  }
  delay(5);
}
