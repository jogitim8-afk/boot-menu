// Desk TV inside the menu program: shows pictures sent over USB and reports touches.
// The protocol is ~/desktv/PROTOCOL.md, section 1.
#pragma once
#include <stdint.h>

// Call after reading '@' from Serial: reads the rest of the line. True = start a cast at this speed.
// Answers "cast no" itself if the speed is refused.
bool readCastCommand(uint32_t& baud);

// Never returns; leaving restarts the board into the menu. baud 0 = opened from the tile:
// waits for "@cast <baud>" first.
[[noreturn]] void runCast(uint32_t baud, bool touchWorks);
