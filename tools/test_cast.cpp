// Tests firmware/src/cast_packet.h on the computer, with the real zlib crc32. From ~/boot-menu:
//   g++ -std=gnu++17 -Wall -Wextra -fsanitize=address,undefined tools/test_cast.cpp -l:libz.so.1 -o /tmp/test_cast && /tmp/test_cast
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>

#include <string>
#include <vector>

#include "../firmware/src/cast_packet.h"

extern "C" unsigned long crc32(unsigned long, const unsigned char*, unsigned);  // zlib (no header needed)

using Bytes = std::vector<uint8_t>;
using namespace cast;

static uint32_t crc(const uint8_t* p, uint32_t n) { return crc32(0, p, n); }

static Bytes packet(uint8_t type, uint8_t seq, const Bytes& payload = {}) {
  Bytes b = {'D', 'C', type, seq};
  for (uint32_t v : {(uint32_t)payload.size(), crc(payload.data(), payload.size())})
    for (int i = 0; i < 4; i++) b.push_back(v >> (8 * i));
  b.insert(b.end(), payload.begin(), payload.end());
  return b;
}
static Bytes image(int x, int y, int w, int h, size_t jpeg = 100) {
  Bytes b;
  for (int v : {x, y, w, h}) { b.push_back(v); b.push_back(v >> 8); }
  for (size_t i = 0; i < jpeg; i++) b.push_back(i * 7);
  return b;
}
static Bytes operator+(Bytes a, const Bytes& b) { a.insert(a.end(), b.begin(), b.end()); return a; }

// Feeds the stream in pieces of `step` bytes (0 = random sizes) and writes down what comes out.
static std::string run(Parser& parser, const Bytes& stream, size_t step) {
  // Exactly the promised size, on the heap, so the sanitizer sees anything written past it.
  static uint8_t* buffer = new uint8_t[MAX_PAYLOAD];
  std::string log;
  for (size_t from = 0; from < stream.size();) {
    size_t n = step ? step : 1 + rand() % 700;
    if (n > stream.size() - from) n = stream.size() - from;
    Bytes piece(stream.begin() + from, stream.begin() + from + n);
    for (size_t at = 0; at < n;) {
      Event event;
      at += parser.feed(piece.data() + at, n - at, event);
      if (event == Event::NEED_BUFFER) parser.giveBuffer(buffer);
      if (event == Event::BAD) log += "bad " + std::to_string(parser.seq) + " " + parser.reason + ";";
      if (event == Event::PACKET) {
        log += "ok " + std::to_string(parser.seq) + ";";
        if (parser.type == IMAGE) assert(parser.length <= MAX_PAYLOAD && parser.payload == buffer);
      }
    }
    from += n;
  }
  return log;
}
static void expect(const Bytes& stream, const std::string& want) {
  for (size_t step : {(size_t)1, (size_t)2, (size_t)13, (size_t)1024, stream.size(), (size_t)0}) {
    Parser parser(crc);
    std::string got = run(parser, stream, step);
    if (got != want) {
      printf("step %zu: got \"%s\", want \"%s\"\n", step, got.c_str(), want.c_str());
      exit(1);
    }
  }
}

int main() {
  assert(crc((const uint8_t*)"123456789", 9) == 0xCBF43926);
  Bytes ping = packet(PING, 9), good = packet(IMAGE, 2, image(0, 0, 320, 240, 9000));
  Bytes light = packet(LIGHT, 3, {0}), leave = packet(EXIT, 4);

  expect(ping + good + light + leave + good, "ok 9;ok 2;ok 3;ok 4;ok 2;");  // split reads, back to back
  expect(Bytes{'x', 'D', 'x', 'D', 'D'} + ping + Bytes{'C', 'D', 0, 255} + ping, "ok 9;ok 9;");  // garbage

  Bytes damaged = good;
  damaged[500] ^= 1;
  expect(damaged + ping, "bad 2 crc;ok 9;");

  Bytes huge = {'D', 'C', IMAGE, 5, 0xff, 0xff, 0xff, 0xff, 0, 0, 0, 0};
  expect(huge + ping, "bad 5 length;ok 9;");
  expect(packet(IMAGE, 6, image(0, 0, 8, 8, MAX_JPEG)) + ping, "ok 6;ok 9;");  // the largest allowed
  Bytes over = packet(IMAGE, 6, image(0, 0, 8, 8, MAX_JPEG + 1));
  over.resize(12);
  expect(over + ping, "bad 6 length;ok 9;");
  Bytes bare = packet(IMAGE, 7, image(0, 0, 8, 8, 0));  // a rectangle with no picture
  bare.resize(12);
  expect(bare + ping, "bad 7 length;ok 9;");
  Bytes wrong = packet(PING, 8);
  wrong[2] = 99;
  expect(wrong + ping, "bad 8 type;ok 9;");

  for (Bytes r : {image(1, 0, 320, 240), image(0, 1, 320, 240), image(320, 0, 1, 1), image(0, 0, 0, 8),
                  image(65535, 65535, 65535, 65535)})
    expect(packet(IMAGE, 1, r) + good, "bad 1 rect;ok 2;");
  expect(packet(IMAGE, 1, image(319, 239, 1, 1)), "ok 1;");

  for (uint8_t type : {CREATE, DATA, FINISH, PLAY, LIST}) {  // for films: the same buffers as pictures
    expect(packet(type, 5, Bytes(20, 'a')) + good + ping, "ok 5;ok 2;ok 9;");
    expect(packet(type, 5, Bytes(MAX_PAYLOAD, 1)) + ping, "ok 5;ok 9;");
    expect(packet(type, 5) + ping, "bad 5 length;ok 9;");
  }

  // Silence in the middle of something: gap() says once what is damaged, and the next one is read.
  auto gapped = [&](Parser& parser) {
    uint8_t about = 0;
    return parser.gap(about) ? "bad " + std::to_string(about) + " " + parser.reason + ";" : std::string();
  };
  {
    Parser parser(crc);  // cut in the picture, the rest arrives late: one report, not two
    assert(run(parser, Bytes(good.begin(), good.begin() + 100), 0).empty() && gapped(parser) == "bad 2 timeout;");
    run(parser, Bytes(good.begin() + 100, good.end()), 0);
    assert(gapped(parser).empty() && gapped(parser).empty() && run(parser, ping, 0) == "ok 9;");
    run(parser, Bytes(ping.begin() + 1, ping.end()), 0);
    assert(gapped(parser) == "bad 10 sync;");
  }
  for (int cut = 1; cut < 12; cut++) {  // cut in the header, after every byte
    Parser parser(crc);
    assert(run(parser, good, 0) == "ok 2;");
    run(parser, Bytes(ping.begin(), ping.begin() + cut), 0);
    assert(gapped(parser) == (cut < 4 ? "bad 3 sync;" : "bad 9 timeout;"));
    assert(run(parser, ping, 0) == "ok 9;" && gapped(parser).empty());
  }
  {
    Parser parser(crc);  // a packet that lost its "D"
    run(parser, Bytes(ping.begin() + 1, ping.end()), 0);
    assert(gapped(parser) == "bad 1 sync;" && gapped(parser).empty());
  }

  // Noise, and packets with random damage: whatever comes, no crash and it recovers.
  srand(1);
  for (int round = 0; round < 3000; round++) {
    Parser parser(crc);
    Bytes s = round % 2 ? good : packet(IMAGE, 1, image(0, 0, 32, 32, rand() % 300 + 1));
    for (int i = rand() % 8; i >= 0; i--) s[rand() % (i % 2 ? 12 : s.size())] = rand();
    for (int i = rand() % 50; i > 0; i--) s.insert(s.begin(), rand() % 3 ? rand() : 'D');
    run(parser, s, 0);
    gapped(parser);
    assert(run(parser, ping, 0) == "ok 9;");
  }

  uint32_t baud = 1;
  for (const char* ok : {"cast 460800", "cast 921600", "cast 1000000", "cast 1500000", "cast 2000000"})
    assert(parseCast(ok, baud) && baud == (uint32_t)atol(ok + 5));
  for (const char* no : {"cast 115200", "cast ", "cast 921600x", "cast -1", "cast 4295888896", "cast 99999999999999"})
    assert(parseCast(no, baud) && baud == 0);
  for (const char* other : {"", "cast", "casts 921600", "123456"}) assert(!parseCast(other, baud));

  puts("cast_packet: all tests passed");
}
