// Finds which parts of a frame changed since the last one, so only those are sent.
// (The same idea as in Boot Dash.)
#pragma once
#include <stdint.h>

constexpr int BAND = 8;  // rows compared together

// Calls send(x, width) for each changed stretch of the band. The rows must start on 4-byte addresses.
template <int W, class Send>
void diffBand(uint8_t* const* now, uint8_t* const* old, Send send) {
  constexpr int WORDS = W / 4;
  uint32_t diff[WORDS] = {};
  for (int r = 0; r < BAND; r++) {
    const uint32_t* a = (const uint32_t*)now[r];
    const uint32_t* b = (const uint32_t*)old[r];
    for (int i = 0; i < WORDS; i++) diff[i] |= a[i] ^ b[i];
  }
  for (int i = 0; i < WORDS;) {
    if (!diff[i]) { i++; continue; }
    int from = i, end = ++i;
    // Join stretches that are close: opening a new window costs about as much.
    while (i < WORDS && i - end < 2) if (diff[i++]) end = i;
    send(from * 4, (end - from) * 4);
    i = end;
  }
}
