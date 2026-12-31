// Three tasks share the work. Core 0 reads the card a few pictures ahead and decodes the lower
// part of each picture; core 1 keeps the beat and decodes the upper part.
#include "films.h"

#include <Arduino.h>
#include <SPI.h>
#include <SdFat.h>

#include "config.h"
#include "display.h"

namespace films {
namespace {

constexpr int CARD_CS = 5, CARD_SCK = 18, CARD_MISO = 19, CARD_MOSI = 23, MAX_FILMS = 32, BLOCKS = 4;
constexpr uint32_t SECTOR = 512, BLOCK = 20480;  // no picture is larger than a block
constexpr char FOLDER[] = "/desktv", UNFINISHED[] = "/desktv/new.tmp";

struct Header {  // the first sector of a file
  char magic[4];
  uint16_t version, fps;
  uint32_t frames, first, stamp, flags;  // first = bytes of picture 0; flag 1 = an everyday film
};
struct Film {
  char name[20];
  uint16_t fps;
  uint32_t frames, first, stamp, flags;
};
struct Frame {
  uint8_t* data;  // null = the film is over
  uint32_t length;
};
struct Part {
  const uint8_t* jpeg;
  uint32_t length;
  cast::Rect rect;
};

SdFs card;
SPIClass wires(VSPI);  // the card has pins of its own: reading it never disturbs the screen
Film known[MAX_FILMS];
int count = 0;
bool cardOk = false;

Painter* upper;
Painter lower;
QueueHandle_t orders, empty, ready;
TaskHandle_t helperTask;
SemaphoreHandle_t helperDone;
Part helperPart;
bool helperGood;
volatile bool halt = false;

const Film* film = nullptr;  // being played
uint32_t shown, late = 0;
int64_t due;
uint8_t level = BRIGHTNESS;
bool dark = false;  // a film has faded out, or was left halfway: its last picture must not come back

FsFile incoming;
char incomingName[20];
uint32_t incomingSize;

// SdFat keeps the card's bus locked after reading or writing, in the name of the task that did it.
// Every task lets go when it is done, or the next one would wait for ever or crash.
struct Turn {
  ~Turn() {
    if (cardOk) card.card()->syncDevice();
  }
};

uint32_t padded(uint32_t n) { return (n + SECTOR - 1) & ~(SECTOR - 1); }

void path(char (&to)[40], const char* name) { snprintf(to, sizeof to, "%s/%s.film", FOLDER, name); }

bool goodName(const char* name) {
  size_t n = strlen(name);
  if (!n || n >= sizeof known[0].name) return false;
  for (const char* c = name; *c; c++)
    if (!islower((unsigned char)*c) && !isdigit((unsigned char)*c) && *c != '_') return false;
  return true;
}

bool readHeader(FsFile& file, Header& h) {
  return file.read(&h, sizeof h) == sizeof h && !memcmp(h.magic, "CLWD", 4) && h.version == 1 && h.fps >= 1 &&
         h.fps <= 60 && h.frames && h.first && padded(h.first) <= BLOCK;
}

void readFilm(const Film& wanted) {
  Turn turn;
  char name[40];
  path(name, wanted.name);
  FsFile file = card.open(name, O_RDONLY);
  uint32_t size = file && file.seekSet(SECTOR) ? wanted.first : 0;
  while (size && !halt) {
    uint8_t* block;
    if (!xQueueReceive(empty, &block, pdMS_TO_TICKS(10))) continue;
    uint32_t whole = padded(size);
    if (whole > BLOCK || file.read(block, whole) != (int)whole) {
      xQueueSend(empty, &block, 0);
      break;  // the card was pulled out or the file is damaged: the film ends here
    }
    Frame frame = {block, size};
    memcpy(&size, block, 4);  // each picture says how large the next one is
    xQueueSend(ready, &frame, portMAX_DELAY);
  }
  file.close();
}

void reader(void*) {
  for (;;) {
    const Film* wanted;
    xQueueReceive(orders, &wanted, portMAX_DELAY);
    readFilm(*wanted);
    Frame end = {nullptr, 0};
    xQueueSend(ready, &end, portMAX_DELAY);
  }
}

void helper(void*) {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    helperGood = lower.show(helperPart.jpeg, helperPart.length, helperPart.rect);
    xSemaphoreGive(helperDone);
  }
}

// Takes one part from the picture's bytes; false if it doesn't fit in them.
bool takePart(const Frame& frame, uint32_t& at, Part& part) {
  if (at + 12 > frame.length) return false;
  memcpy(&part.rect, frame.data + at, 8);
  memcpy(&part.length, frame.data + at + 8, 4);
  part.jpeg = frame.data + at + 12;
  if (part.length > frame.length - at - 12) return false;
  at += 12 + part.length;
  const cast::Rect& r = part.rect;
  return r.w && r.h && r.x + r.w <= cast::SCREEN_W && r.y + r.h <= cast::SCREEN_H;
}

void draw(const Frame& frame) {
  Part parts[2];
  uint32_t at = 8;
  int n = min<int>(frame.data[4], 2);
  for (int i = 0; i < n; i++)
    if (!takePart(frame, at, parts[i])) return;
  // Nothing else may use the bus meanwhile, as the other core sends too.
  void (*between)() = upper->between;
  upper->between = nullptr;
  if (n == 2) {
    helperPart = parts[1];
    xTaskNotifyGive(helperTask);
  }
  if (n) upper->show(parts[0].jpeg, parts[0].length, parts[0].rect);
  if (n == 2) xSemaphoreTake(helperDone, portMAX_DELAY);
  settleScreen();
  upper->between = between;
}

void fade() {  // a film comes out of the dark and goes back into it
  uint32_t steps = film->fps / 4 + 1, near = min(shown, film->frames - 1 - min(shown, film->frames - 1));
  lcd.setBrightness(near >= steps ? level : level * (near + 1) / (steps + 1));
}

const Film* find(const char* name) {
  for (int i = 0; i < count; i++)
    if (!strcmp(known[i].name, name)) return &known[i];
  return nullptr;
}

bool startFilm(const Film* wanted) {
  stop();
  if (!wanted) return false;
  xQueueSend(orders, &wanted, portMAX_DELAY);
  film = wanted;
  shown = 0;
  due = 0;
  dark = true;
  return true;
}

}  // namespace

bool begin(Painter& mine) {
  if (orders) return true;
  upper = &mine;
  empty = xQueueCreate(BLOCKS, sizeof(uint8_t*));
  ready = xQueueCreate(BLOCKS + 1, sizeof(Frame));
  helperDone = xSemaphoreCreateBinary();
  if (!empty || !ready || !helperDone || !lower.begin()) return false;
  for (int i = 0; i < BLOCKS; i++) {
    uint8_t* block = (uint8_t*)heap_caps_malloc(BLOCK, MALLOC_CAP_8BIT);
    if (!block) return false;
    xQueueSend(empty, &block, 0);
  }
  orders = xQueueCreate(1, sizeof(const Film*));
  return orders && xTaskCreatePinnedToCore(reader, "films", 4096, nullptr, 3, nullptr, 0) == pdPASS &&
         xTaskCreatePinnedToCore(helper, "helper", 4096, nullptr, 1, &helperTask, 0) == pdPASS;
}

bool findCard() {
  stop();
  Turn turn;
  count = 0;
  if (!cardOk) {
    wires.begin(CARD_SCK, CARD_MISO, CARD_MOSI, CARD_CS);
    for (int mhz : {20, 10, 4})  // the fastest that this card and its wires can do
      if ((cardOk = card.begin(SdSpiConfig(CARD_CS, DEDICATED_SPI | USER_SPI_BEGIN, SD_SCK_MHZ(mhz), &wires)))) break;
  }
  if (!cardOk) return false;
  FsFile folder = card.open(FOLDER, O_RDONLY), file;
  while (folder && count < MAX_FILMS && file.openNext(&folder, O_RDONLY)) {
    char name[40];
    Header h;
    size_t n = file.getName(name, sizeof name);
    if (n > 5 && !strcmp(name + n - 5, ".film")) {
      name[n - 5] = 0;
      if (goodName(name) && readHeader(file, h)) {
        Film& f = known[count++];
        strcpy(f.name, name);
        f.fps = h.fps;
        f.frames = h.frames;
        f.first = h.first;
        f.stamp = h.stamp;
        f.flags = h.flags;
      }
    }
    file.close();
  }
  return count;
}

void list(void (*say)(const char*, ...)) {
  if (!cardOk) say("card none %u", (unsigned)card.sdErrorCode());
  else say("card ok %u", (unsigned)(card.card()->sectorCount() / 2048));
  for (int i = 0; i < count; i++)
    say("film %s %u %u %u", known[i].name, known[i].fps, (unsigned)known[i].frames, (unsigned)known[i].stamp);
}

bool start(const char* name) { return startFilm(find(name)); }

bool startNext() {
  static uint8_t bag[MAX_FILMS];  // nothing twice until everything has had its turn
  static int left = 0;
  static const Film* before = nullptr;
  if (!left) {
    for (int i = 0; i < count; i++)
      if (known[i].flags & 1) bag[left++] = i;
    for (int i = left - 1; i > 0; i--) std::swap(bag[i], bag[esp_random() % (i + 1)]);
    if (left > 1 && &known[bag[left - 1]] == before) std::swap(bag[left - 1], bag[0]);
  }
  return left && startFilm(before = &known[bag[--left]]);
}

bool cardLost() { return !cardOk; }
bool playing() { return film; }
const char* current() { return film ? film->name : ""; }

bool step() {
  if (!film) return false;
  int64_t now = esp_timer_get_time(), period = 1000000 / film->fps;
  if (due - now > 1500) {
    delay(1);
    return true;
  }
  Frame frame;
  if (!xQueueReceive(ready, &frame, pdMS_TO_TICKS(2))) return true;  // the card is slow: keep the last picture
  if (!frame.data) {
    if (shown < film->frames) cardOk = false;  // it was pulled out, or the file is damaged
    film = nullptr;
    return false;
  }
  while ((now = esp_timer_get_time()) < due) {}
  if (due && now - due > 3000) late++;
  due = due && now - due < period / 2 ? due + period : now + period;  // after a hold-up go on, don't rush
  fade();
  draw(frame);
  shown++;
  xQueueSend(empty, &frame.data, 0);
  return true;
}

void stop() {
  if (film) {
    halt = true;
    for (Frame frame; xQueueReceive(ready, &frame, portMAX_DELAY) && frame.data;) xQueueSend(empty, &frame.data, 0);
    halt = false;
    film = nullptr;
  }
  if (!dark) return;
  dark = false;
  lcd.fillScreen(TFT_BLACK);
  lcd.setBrightness(level);
}

void light(uint8_t to) {
  level = to;
  if (!film && !dark) lcd.setBrightness(to);
}

bool create(const char* name, uint32_t size) {
  stop();
  Turn turn;
  incoming.close();
  if (!cardOk || !goodName(name)) return false;
  if (!card.exists(FOLDER) && !card.mkdir(FOLDER)) return false;
  incoming = card.open(UNFINISHED, O_RDWR | O_CREAT | O_TRUNC);
  strcpy(incomingName, name);
  incomingSize = size;
  return incoming && incoming.preAllocate(size);  // in one piece, so that it reads fast
}

bool append(const uint8_t* data, uint32_t length) {
  Turn turn;
  return incoming && incoming.curPosition() + length <= incomingSize && incoming.write(data, length) == length;
}

bool finish() {
  Turn turn;
  Header h;
  bool good = incoming && incoming.curPosition() == incomingSize && incoming.sync() && incoming.seekSet(0) &&
              readHeader(incoming, h);
  incoming.close();
  if (!good) return false;
  char name[40];
  path(name, incomingName);
  if (card.exists(name)) card.remove(name);
  return card.rename(UNFINISHED, name) && findCard();
}

uint32_t lateCount() {
  uint32_t n = late;
  late = 0;
  return n;
}

}  // namespace films
