# Start-up menu

The first screen on the ESP32-2432S032R: pick DeskDash, Boot Dash, Slip Up or the name card.
Touch a tile, or use BOOT: tap = next, hold = open. RESET always comes back to the menu; in the name card, tapping BOOT does too.

- `firmware/`: the menu. `partitions.csv` lists the slots (4 MB in total, nearly full)
- `tools/make_art.py`: draws the tiles (`art/` holds the pictures), run it with `~/namecard/.venv/bin/python`
- `tools/flash.py`: checks that everything fits, then puts it all on the board (`--check` = only check)
- `apps/`: DeskDash, Boot Dash and Slip Up exactly as they were on the board on 2026-12-25. To update one, put its new firmware.bin here; it must be a version that returns to the menu
- The name card comes from `~/namecard` (`pio run -d firmware -e menu`)

Build: `pio run -d firmware`. Put it on the board: `~/namecard/switch.sh menu`.
