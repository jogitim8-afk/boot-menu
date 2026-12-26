// Runs Sling (~/sling) inside the menu program: the flash has no room for another slot.
#pragma once

// Never returns; RESET goes back to the menu. touchWorks: the screen counts as a button too.
[[noreturn]] void runSling(bool touchWorks);
