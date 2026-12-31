// Desk TV's packets and the @cast command (~/desktv/PROTOCOL.md, section 1).
// No hardware code here, so tools/test_cast.cpp can test it on the computer.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>

namespace cast {

constexpr int SCREEN_W = 320, SCREEN_H = 240;
constexpr uint32_t MAX_JPEG = 30000, MAX_PAYLOAD = 8 + MAX_JPEG;  // the 8 are x, y, w, h
enum Type : uint8_t { PING = 1, IMAGE, LIGHT, EXIT, CREATE, DATA, FINISH, PLAY, LIST };
// Whose contents go into a buffer from giveBuffer().
inline bool isLarge(uint8_t type) { return type == IMAGE || type >= CREATE; }

// The text after '@' in a command line, without the newline: "cast <baud>".
// Returns false if it is no cast command; baud is 0 if the speed is refused.
inline bool parseCast(const char* line, uint32_t& baud) {
  if (strncmp(line, "cast ", 5)) return false;
  const char* digits = line + 5;
  uint32_t n = 0;
  for (const char* p = digits; *p; p++) {
    if (*p < '0' || *p > '9' || n > 10000000) { n = 0; break; }
    n = n * 10 + (*p - '0');
  }
  baud = n == 460800 || n == 921600 || n == 1000000 || n == 1500000 || n == 2000000 ? n : 0;
  return true;
}

struct Rect {
  uint16_t x, y, w, h;
};
inline Rect rectOf(const uint8_t* p) {
  auto u16 = [p](int i) { return (uint16_t)(p[i] | p[i + 1] << 8); };  // not "word": Arduino has a macro word()
  return {u16(0), u16(2), u16(4), u16(6)};
}

enum class Event {
  NONE,         // all bytes used, nothing to report
  NEED_BUFFER,  // a picture or part of a film follows: call giveBuffer(), then go on feeding
  PACKET,       // a good packet: type, seq, length, payload
  BAD,          // a damaged one: seq, reason; the next "DC" is looked for
};

class Parser {
 public:
  using Crc = uint32_t (*)(const uint8_t*, uint32_t);  // the same as zlib's crc32
  explicit Parser(Crc crc) : crc_(crc) {}

  uint8_t type = 0, seq = 0;
  uint32_t length = 0;
  const uint8_t* payload = nullptr;
  const char* reason = "";
  uint32_t skipped = 0;  // bytes thrown away while looking for "DC"

  // Room for MAX_PAYLOAD bytes. After a good packet of a large type it belongs to the caller again.
  void giveBuffer(uint8_t* buffer) { buffer_ = buffer; }

  // Call when no bytes have come for a while: forgets what is unfinished. True if the sender has to
  // hear about it: packet `about` is damaged, see `reason`.
  bool gap(uint8_t& about) {
    bool cut = have_ >= 4, lost = have_ || skipped;  // four bytes are enough to know its number
    about = cut ? head_[3] : seq + 1;
    abort();
    skipped = 0;
    if (cut) {
      reason = "timeout";
      return rest_ = true;
    }
    if (!lost) return false;
    if (rest_) return rest_ = false;  // only the end of the packet reported before
    reason = "sync";
    return true;
  }

  // Takes bytes up to the next event and returns how many it used.
  size_t feed(const uint8_t* data, size_t n, Event& event) {
    size_t used = 0;
    event = Event::NONE;
    while (used < n) {
      if (have_ < HEADER) {
        uint8_t c = data[used++];
        if (have_ == 0) { have_ = c == 'D'; skipped += !have_; continue; }
        if (have_ == 1) { have_ = c == 'C' ? 2 : c == 'D'; skipped += have_ ? 0 : 2; continue; }
        head_[have_++] = c;
        if (have_ < HEADER) continue;
        type = head_[2];
        seq = head_[3];
        length = u32(4);
        got_ = 0;
        if (type < PING || type > LIST) return bad("type", used, event);
        uint32_t least = type == IMAGE ? 9 : isLarge(type) || type == LIGHT, most = isLarge(type) ? MAX_PAYLOAD : least;
        if (length < least || length > most)
          return bad("length", used, event);
        if (!length) return finish(used, event);
      } else {
        uint8_t* to = isLarge(type) ? buffer_ : &light_;
        if (!to) break;
        size_t take = n - used < length - got_ ? n - used : length - got_;
        memcpy(to + got_, data + used, take);
        used += take;
        got_ += take;
        if (got_ == length) return finish(used, event);
      }
    }
    if (have_ == HEADER && isLarge(type) && !buffer_) event = Event::NEED_BUFFER;
    return used;
  }

 private:
  static constexpr int HEADER = 12;  // 'D' 'C' type seq length crc
  Crc crc_;
  uint8_t head_[HEADER] = {};
  uint8_t light_ = 0;
  uint8_t* buffer_ = nullptr;
  int have_ = 0;       // header bytes so far
  uint32_t got_ = 0;   // payload bytes so far
  bool rest_ = false;  // the end of a packet that was given up may still come

  void abort() { have_ = got_ = 0; }

  uint32_t u32(int i) const {
    return head_[i] | head_[i + 1] << 8 | head_[i + 2] << 16 | (uint32_t)head_[i + 3] << 24;
  }
  size_t bad(const char* why, size_t used, Event& event) {
    reason = why;
    event = Event::BAD;
    abort();
    return used;
  }
  size_t finish(size_t used, Event& event) {
    payload = isLarge(type) ? buffer_ : &light_;
    if (crc_(payload, length) != u32(8)) return bad("crc", used, event);
    if (type == IMAGE) {
      Rect r = rectOf(payload);
      if (!r.w || !r.h || r.x + r.w > SCREEN_W || r.y + r.h > SCREEN_H) return bad("rect", used, event);
    }
    if (isLarge(type)) buffer_ = nullptr;
    event = Event::PACKET;
    rest_ = false;
    abort();
    return used;
  }
};

}  // namespace cast
