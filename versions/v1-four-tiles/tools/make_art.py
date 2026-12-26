"""Draws the menu: firmware/src/art.bin (and preview.png). Run with ~/namecard/.venv/bin/python from anywhere."""
import pathlib, numpy as np
from PIL import Image, ImageDraw, ImageFont
R = pathlib.Path(__file__).resolve().parent.parent; A = R / "art"
W, H, S = 148, 78, 4                       # tile size (same as main.cpp); S = drawn this many times bigger
ICON, IX, TX = 52, 9, 69                   # icon size, icon x, text x
CARD, EDGE, GREY = (16, 20, 24), (24, 28, 32), (132, 134, 140)
TILES = [("DeskDash", "dashboard", (57, 138, 255), "deskdash"), ("Boot Dash", "jump game", (255, 121, 24), "bootdash"),
         ("Slip Up", "climb game", (33, 195, 231), "slipup"), ("Timur", "name card", (124, 92, 255), "card")]
def font(size, weight):
    f = ImageFont.truetype(str(A / "outfit.ttf"), size * S); f.set_variation_by_axes([weight]); return f
def icon(name, colour):
    n = ICON * S
    if name == "card":                     # the "1% better everyday" graph from the name card
        im = Image.new("RGB", (n, n), colour); d = ImageDraw.Draw(im)
        for k, h in enumerate((5, 9, 15, 23, 33)):
            x = 8 + k * 7.5; d.rounded_rectangle((x * S, (41 - h) * S, (x + 5.5) * S, 41 * S), 1.5 * S, (255, 255, 255))
        d.rounded_rectangle((7 * S, 43 * S, 45 * S, 45 * S), S, (44, 28, 110))
    else:                                  # the icons of the first menu
        im = Image.open(A / f"{name}.png").convert("RGB").crop((10, 12, 86, 88))
        a = np.array(im); c = a[38, 2].copy()
        for y, x in np.ndindex(76, 76):    # square off its rounded corners; new ones are cut below
            if min(x, 75 - x) + min(y, 75 - y) < 9: a[y, x] = c
        im = Image.fromarray(a).resize((n, n), Image.LANCZOS)
    m = Image.new("L", (n, n)); ImageDraw.Draw(m).rounded_rectangle((0, 0, n - 1, n - 1), 9 * S, 255)
    return im, m
def tile(name, sub, colour, key, lit):
    im = Image.new("RGB", (W * S, H * S)); d = ImageDraw.Draw(im)
    d.rounded_rectangle((0, 0, W * S - 1, H * S - 1), 13 * S, colour if lit else CARD, (255, 255, 255) if lit else EDGE, 2 * S if lit else S)
    i, m = icon(key, colour); im.paste(i, (IX * S, (H - ICON) // 2 * S), m)
    for t, f, y, c in ((name, font(15, 600), 37, (255, 255, 255)), (sub, font(12, 400), 53, (255, 255, 255) if lit else GREY)):
        assert TX * S + f.getlength(t) <= (W - 5) * S, f"{t} is too wide"
        d.text((TX * S, y * S), t, c, font=f, anchor="ls")
    return im.resize((W, H), Image.LANCZOS)
old = Image.open(A / "old-screen.png").convert("RGB")
parts = [old.crop((0, 6, 320, 48)), old.crop((0, 204, 320, 238))]     # title and hint
parts += [tile(*t, lit) for lit in (False, True) for t in TILES]
def raw(im):
    a = np.array(im).astype(np.uint16); return ((a[..., 0] >> 3 << 11) | (a[..., 1] >> 2 << 5) | a[..., 2] >> 3).astype(">u2").tobytes()
(R / "firmware/src/art.bin").write_bytes(b"".join(map(raw, parts)))
p = Image.new("RGB", (320, 240)); p.paste(parts[0], (0, 0)); p.paste(parts[1], (0, 206))
for k in range(4): p.paste(parts[2 + k + (4 if k == 3 else 0)], (8 + k % 2 * 156, 42 + k // 2 * 84))
p.save(R / "preview.png")
