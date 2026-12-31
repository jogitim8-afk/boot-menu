# Start-up menu

The first screen on the ESP32-2432S032R: pick DeskDash, Boot Dash, Slip Up, the name card, Sling or Desk TV.
Touch a tile, or use BOOT: tap = next, hold = open. RESET always comes back to the menu; in the name card, tapping BOOT does too.

- `firmware/`: the menu. `partitions.csv` lists the slots (4 MB in total, nearly full)
- Sling (orbit game) runs inside the menu program, as there is no room for another slot. Its code is in `~/sling/core`; `game_host.cpp` does the screen (60 fps, two cores), touch or BOOT, and saving
- Desk TV (videos and music from the computer) also runs inside the menu program: `cast_host.cpp` receives pictures over USB and reports touches, `cast_packet.h` checks the packets. The protocol is `~/desktv/PROTOCOL.md`, section 1. Test of the packet code: `g++ -std=gnu++17 -Wall -Wextra -fsanitize=address,undefined tools/test_cast.cpp -l:libz.so.1 -o /tmp/test_cast && /tmp/test_cast`
- Clawd's films play from the memory card without a computer (`films.cpp`, decoded by both cores in `painter.cpp`): open the Desk TV tile, or leave the board alone for 10 s after power-on if Desk TV was the last tile. `~/desktv/tools/card.py` puts them on the card
- `tools/make_art.py`: draws the tiles (`art/` holds the pictures) and sets where they go (`art.bin`, `art.h`), run it with `~/namecard/.venv/bin/python`
- `tools/flash.py`: checks that everything fits, then puts it all on the board, pausing the `desktv` service if it runs (`--check` = only check, `--only menu` = write just the menu, Sling and Desk TV)
- `apps/`: DeskDash, Boot Dash and Slip Up exactly as they were on the board on 2026-12-25. To update one, put its new firmware.bin here; it must be a version that returns to the menu
- `apps/deskdash.bin` is not in git, because the WiFi password is inside it. On a new computer, copy it over yourself before running `tools/flash.py`
- The name card comes from `~/namecard` (`pio run -d firmware -e menu`)

Build: `pio run -d firmware`. Put it on the board: `~/namecard/switch.sh menu`.

## License

MIT, see `LICENSE`. The Outfit font (`art/outfit.ttf`) has its own license, the SIL Open Font License: `art/outfit-OFL.txt`.
