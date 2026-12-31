// Clawd's films on the memory card, played without a computer. The files are made and put there by
// ~/desktv/tools/card.py; the format is in ~/desktv/PROTOCOL.md, section 3.
#pragma once
#include <stdint.h>

#include "painter.h"

namespace films {

bool begin(Painter& mine);       // the calling task's Painter. False: out of memory
bool findCard();                 // looks for a card and its films; true if there are any
void list(void (*say)(const char*, ...));  // "card <state>", then "film <name> <pictures/s> <pictures> <stamp>" each

bool start(const char* name);    // false: no such film, or its file is damaged
bool startNext();                // one of the everyday films, in random order
bool cardLost();                 // a film ended too early: call findCard() again
bool playing();
const char* current();
// Call often. Shows the next picture when it is due; false when the film has just ended.
bool step();
void stop();
void light(uint8_t level);       // films fade in and out from this brightness

// Receiving a film. The new file replaces the old one only when it is complete.
bool create(const char* name, uint32_t size);
bool append(const uint8_t* data, uint32_t length);
bool finish();

uint32_t lateCount();            // pictures that came more than 3 ms late since the last call
}  // namespace films
