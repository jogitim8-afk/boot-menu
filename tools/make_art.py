"""Draws the menu: firmware/src/art.bin and art.h (and preview.png). Run with ~/namecard/.venv/bin/python from anywhere."""
import pathlib, numpy as np
from PIL import Image, ImageDraw, ImageFont
R = pathlib.Path(__file__).resolve().parent.parent; A = R / "art"; SRC = R / "firmware/src"
S = 4                                      # everything is drawn this many times bigger
TITLE_H, HINT_Y, HINT_H = 42, 206, 34
H, ROW = 50, 55                            # tile height and from one row to the next
NARROW = 148                               # tile width: two in a row
ICON, IX, GAP = 38, 7, 8                   # icon size, icon x, space between icon and text
CARD, EDGE, GREY = (16, 20, 24), (24, 28, 32), (132, 134, 140)
# In the order of the keys 1-6 and of the stored "last" choice; the key is also the slot in partitions.csv.
TILES = [("DeskDash", "dashboard", (57, 138, 255), "deskdash"), ("Boot Dash", "jump game", (255, 121, 24), "bootdash"),
         ("Slip Up", "climb game", (33, 195, 231), "slipup"), ("Timur", "name card", (124, 92, 255), "card"),
         ("Sling", "orbit game", (255, 92, 138), "sling"), ("Desk TV", "videos + music", (46, 196, 130), "desktv")]
def place(i):                              # x, y, width of tile i
    return 8 + i % 2 * 156, 44 + i // 2 * ROW, NARROW
def hit(i):                                # where a touch counts: neighbours share the gap between them
    y = TITLE_H + (i // 2) * ROW
    x0 = i % 2 * 160
    return x0, y, x0 + 160, min(y + ROW, HINT_Y)
def font(size, weight):
    f = ImageFont.truetype(str(A / "outfit.ttf"), size * S); f.set_variation_by_axes([weight]); return f
def icon(name, colour):
    n = 52 * S                             # drawn on a 52 x 52 grid, then shrunk to ICON
    im = Image.new("RGB", (n, n), colour); d = ImageDraw.Draw(im)
    box = lambda x, y, r: ((x - r) * S, (y - r) * S, (x + r) * S, (y + r) * S)
    if name == "card":                     # the "1% better everyday" graph from the name card
        for k, h in enumerate((5, 9, 15, 23, 33)):
            x = 8 + k * 7.5; d.rounded_rectangle((x * S, (41 - h) * S, (x + 5.5) * S, 41 * S), 1.5 * S, (255, 255, 255))
        d.rounded_rectangle((7 * S, 43 * S, 45 * S, 45 * S), S, (44, 28, 110))
    elif name == "sling":                  # a planet, the orbit around it and the ship on it
        d.ellipse(box(26, 26, 19), outline=(255, 255, 255), width=int(2.5 * S))
        d.ellipse(box(26, 26, 10), (108, 28, 78))
        d.ellipse(box(23, 23, 3.5), (170, 58, 118))
        d.ellipse(box(39.5, 12.5, 7.5), colour)
        d.ellipse(box(39.5, 12.5, 5.5), (255, 236, 120))
    elif name == "desktv":                 # a small old TV with its antenna, playing
        for x, y in ((15, 6), (37, 6)):
            d.line((26 * S, 17 * S, x * S, y * S), (255, 255, 255), int(2.5 * S)); d.ellipse(box(x, y, 2.5), (255, 255, 255))
        d.rounded_rectangle((7 * S, 15 * S, 45 * S, 43 * S), 6 * S, (255, 255, 255))
        for x in (14, 34): d.rounded_rectangle((x * S, 42 * S, (x + 4) * S, 47 * S), S, (255, 255, 255))
        d.rounded_rectangle((11 * S, 19 * S, 41 * S, 39 * S), 3 * S, (14, 84, 58))
        d.polygon([(22 * S, 23 * S), (22 * S, 35 * S), (33 * S, 29 * S)], (255, 236, 120))
    else:                                  # the icons of the first menu
        old = Image.open(A / f"{name}.png").convert("RGB").crop((10, 12, 86, 88))
        a = np.array(old); c = a[38, 2].copy()
        for y, x in np.ndindex(76, 76):    # square off its rounded corners; new ones are cut below
            if min(x, 75 - x) + min(y, 75 - y) < 9: a[y, x] = c
        im = Image.fromarray(a).resize((n, n), Image.LANCZOS)
    im = im.resize((ICON * S, ICON * S), Image.LANCZOS)
    m = Image.new("L", im.size); ImageDraw.Draw(m).rounded_rectangle((0, 0, ICON * S - 1, ICON * S - 1), 8 * S, 255)
    return im, m
def tile(i, lit):
    name, sub, colour, key = TILES[i]; w = place(i)[2]
    im = Image.new("RGB", (w * S, H * S)); d = ImageDraw.Draw(im)
    d.rounded_rectangle((0, 0, w * S - 1, H * S - 1), 11 * S, colour if lit else CARD, (255, 255, 255) if lit else EDGE, 2 * S if lit else S)
    lines = ((name, font(16, 600), 23, (255, 255, 255)), (sub, font(12, 400), 39, (255, 255, 255) if lit else GREY))
    text = max(f.getlength(t) for t, f, _, _ in lines) / S
    tx = IX + ICON + GAP
    assert tx + text <= w - 5, f"{name} is too wide"
    pic, m = icon(key, colour); im.paste(pic, (IX * S, (H - ICON) // 2 * S), m)
    for t, f, y, c in lines: d.text((tx * S, y * S), t, c, font=f, anchor="ls")
    return im.resize((w, H), Image.LANCZOS)

old = Image.open(A / "old-screen.png").convert("RGB")
parts = [old.crop((0, 6, 320, 6 + TITLE_H)), old.crop((0, 204, 320, 204 + HINT_H))]     # title and hint
parts += [tile(i, lit) for i in range(len(TILES)) for lit in (False, True)]

# One palette for all pictures: art.bin is then one byte per pixel.
pixels = np.concatenate([np.array(p).reshape(-1, 3) for p in parts])
q = Image.fromarray(pixels[None]).quantize(256, Image.Quantize.MEDIANCUT, kmeans=20, dither=Image.Dither.NONE)
rgb = np.array(q.getpalette()[:768], np.uint16).reshape(-1, 3)
colours = (rgb[:, 0] >> 3 << 11) | (rgb[:, 1] >> 2 << 5) | rgb[:, 2] >> 3
data = q.tobytes()
(SRC / "art.bin").write_bytes(data)
at = np.cumsum([0] + [p.width * p.height for p in parts]).tolist()
shown = q.convert("RGB").tobytes()                   # the pictures as the screen will show them
parts = [Image.frombytes("RGB", p.size, shown[a * 3:b * 3]) for p, a, b in zip(parts, at, at[1:])]

rows = []
for i, t in enumerate(TILES):
    x, y, w = place(i); x0, y0, x1, y1 = hit(i)
    assert x0 <= x and x + w <= x1 and y0 <= y and y + H <= y1, f"{t[0]}: touch area is smaller than the tile"
    rows.append(f'    {{"{t[3]}", {x}, {y}, {w}, {x0}, {y0}, {x1}, {y1}, {at[2 + 2 * i]}, {at[3 + 2 * i]}}},')
swapped = [f"0x{int((c >> 8) | (c & 255) << 8):04x}" for c in colours] + ["0x0000"] * (256 - len(colours))
(SRC / "art.h").write_text("\n".join([
    "// Made by tools/make_art.py together with art.bin. Change it there.",
    "#pragma once", "#include <stdint.h>", "",
    "struct Tile {",
    "  const char* name;          // the slot in partitions.csv (Sling and Desk TV have none)",
    "  int16_t x, y, w;           // on the screen",
    "  int16_t x0, y0, x1, y1;    // where a touch counts",
    "  uint32_t plain, lit;       // where its pictures start in art.bin",
    "};", "",
    f"constexpr int COUNT = {len(TILES)}, SLING = {[t[3] for t in TILES].index('sling')}, DESKTV = {[t[3] for t in TILES].index('desktv')};",
    f"constexpr int TITLE_H = {TITLE_H}, HINT_Y = {HINT_Y}, HINT_H = {HINT_H}, TILE_H = {H};",
    f"constexpr uint32_t TITLE_AT = {at[0]}, HINT_AT = {at[1]};", "",
    "constexpr Tile TILES[COUNT] = {", *rows, "};", "",
    "// RGB565 with the bytes swapped, as the screen wants them.",
    "constexpr uint16_t ART_COLOURS[256] = {",
    *("    " + ", ".join(swapped[i:i + 10]) + "," for i in range(0, 256, 10)), "};", ""]))

p = Image.new("RGB", (320, 240)); p.paste(parts[0], (0, 0)); p.paste(parts[1], (0, HINT_Y))
for i in range(len(TILES)): p.paste(parts[2 + 2 * i + (i == 5)], place(i)[:2])     # Desk TV chosen
p.save(R / "preview.png")
