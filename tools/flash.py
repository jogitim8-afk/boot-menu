"""Puts the start-up menu and all its programs on the board: python tools/flash.py [port] [--check] [--only menu]
--only menu writes just the menu (Sling is part of it) and leaves the other programs alone.
Saved data (WiFi, scores, touch calibration) is kept. Stop deskdash-agent first.
The Desk TV service (desktv) holds the port too: it is stopped for the writing and started again."""
import csv, pathlib, struct, subprocess, sys
R = pathlib.Path(__file__).resolve().parent.parent
HOME = pathlib.Path.home()
args = [a for a in sys.argv[1:] if a != "--check"]
only = "--only" in args
if only:
    i = args.index("--only"); assert args[i + 1:i + 2] == ["menu"], "only the menu can be written alone: --only menu"
    del args[i:i + 2]
port = args[0] if args else "/dev/ttyUSB0"
BUILD = R / "firmware/.pio/build/cyd32"
FILES = {"menu": BUILD / "firmware.bin", "card": HOME / "namecard/firmware/.pio/build/menu/firmware.bin",
         **{n: R / f"apps/{n}.bin" for n in ("deskdash", "bootdash", "slipup")}}
PY = HOME / ".platformio/penv/bin/python"; TOOL = HOME / ".platformio/packages/tool-esptoolpy/esptool.py"
def app(path):                                  # the program without the empty space after it
    d = path.read_bytes(); assert d[0] == 0xE9, f"{path} is not a program"
    p = 24
    for _ in range(d[1]): p += 8 + int.from_bytes(d[p + 4:p + 8], "little")
    end = (p + 16) // 16 * 16 + (32 if d[23] else 0); assert end <= len(d), f"{path} is cut short"
    return d[:end]
out = R / "firmware/.pio/flash"; out.mkdir(parents=True, exist_ok=True)
(out / "otadata.bin").write_bytes(b"\xff" * 0x2000)   # empty = start with the menu
write = ["0x8000", str(BUILD / "partitions.bin"), "0xe000", str(out / "otadata.bin")]
slots = [[c.strip() for c in row[:5]] for row in csv.reader(l for l in open(R / "firmware/partitions.csv") if not l.startswith("#"))]
built = (BUILD / "partitions.bin").read_bytes()       # the table that is written must be the one in the csv
built = [built[i:i + 32] for i in range(0, len(built), 32) if built[i:i + 2] == b"\xaaP"]
assert [(e[12:28].rstrip(b"\0").decode(), *struct.unpack("<II", e[4:12])) for e in built] == \
    [(n, int(start, 16), int(size, 16)) for n, _, _, start, size in slots], "partitions.csv has changed: build the menu first"
for name, kind, _, start, size in slots:
    if kind != "app" or (only and name != "menu"): continue
    d = app(FILES[name]); room = int(size, 16) - len(d)
    print(f"{name:9} {len(d) // 1024:5} KB, {room // 1024} KB free"); assert room >= 0, f"{name} does not fit"
    f = out / f"{name}.bin"; f.write_bytes(d); write += [start, str(f)]
    r = subprocess.run([PY, TOOL, "--chip", "esp32", "image_info", "--version", "1", f], capture_output=True, text=True)
    assert "(valid)" in r.stdout and "invalid" not in r.stdout, f"{name}: bad checksum\n{r.stdout}"
if only: write = write[2:]                             # without the table of slots
if "--check" not in sys.argv:
    def service(*what): return subprocess.run(["systemctl", "--user", *what, "desktv"], capture_output=True, text=True)
    was_on = service("is-active").stdout.strip() in ("active", "activating", "reloading")
    if was_on: service("stop").check_returncode()
    try:
        subprocess.run([PY, TOOL, "--chip", "esp32", "--port", port, "--baud", "460800", "write_flash", *write], check=True)
    finally:
        if was_on: service("start").check_returncode()
