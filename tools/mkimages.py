#!/usr/bin/env python3
"""Draw the Pocket's library images for PocketNetHack.

  platform  Platforms/_images/nethack.bin, 521x165: the title, "NetHack",
            in the port's own 6x8 font enlarged, over a faint dungeon map
            in the same font: the text game underneath.
  icon      Cores/<Author.Core>/icon.bin, 36x36: a shield with the hero,
            '@', cut out of it, on an 18x18 grid shown at 2x2 pixels, as
            Analogue recommends.

The letters come from src/fonts/font_6x8.c, drawn for this project.

Format (as PocketAngband's tools/mkimages.py found it): 16-bit pixels with
the value in the upper 8 bits, big-endian, the image rotated 90 degrees
counter-clockwise and its rows stored top to bottom. The value is ink: the
Pocket shows 255 minus it, so 0 is the light background. The PNG previews
show the images as the Pocket does.

    python3 tools/mkimages.py platform FONT_6X8_C OUT.bin [PREVIEW.png]
    python3 tools/mkimages.py icon FONT_6X8_C OUT.bin [PREVIEW.png]

Copyright (c) 2026 PocketNetHack contributors. NetHack General Public
License; see LICENSE.
"""
import re
import struct
import sys
import zlib

PLAT_W, PLAT_H = 521, 165
ICON = 36

TITLE = "NetHack"
TITLE_SCALE = 8             # 6x8 cells become 48x64
TITLE_INK = 0xFF            # black
MAP_SCALE = 2               # 12x16 cells, the game's large map font
MAP_INK = 0x38              # a light grey: a hint, not a picture
PLATE = 10                  # clear margin round the title, in pixels

# A dungeon level as the game draws it, in 12x16 cells (43 x 10 fill the
# image). Rooms, corridors, doors, the hero, a pet, a few monsters and
# things.
MAP = [
    "-----------        #####      ----------  ",
    "|.........|       ##   #      |....<...|  ",
    "|..$......+########    ##     |........|  ",
    "|.........|              #    |.F......-##",
    "-----.-----              #####+........| #",
    "     #                        ----------  #",
    " #####         -------------              #",
    " #  --------   |..@.d......+###############",
    " ###+..%...|   |.......!...|              ",
    "    |...>..|   -------------              ",
]


def load_font(path):
    """The 6x8 font's bits: 256 glyphs of 8 rows, MSB the leftmost pixel."""
    src = open(path, encoding="utf-8").read()
    body = src[src.index("{") + 1:src.index("};")]
    words = [int(w, 16) for w in re.findall(r"0x[0-9a-fA-F]+", body)]
    if len(words) != 256 * 8:
        sys.exit("%s: expected 256 glyphs of 8 rows" % path)
    return [words[i * 8:(i + 1) * 8] for i in range(256)]


def text(buf, w, h, font, x0, y0, s, scale, ink):
    """Draw s with its top-left at (x0, y0), each font pixel scale x scale."""
    for k, ch in enumerate(s):
        rows = font[ord(ch)]
        for r in range(8):
            for c in range(6):
                if not rows[r] & (0x8000 >> c):
                    continue
                for y in range(y0 + r * scale, y0 + (r + 1) * scale):
                    for x in range(x0 + (k * 6 + c) * scale,
                                   x0 + (k * 6 + c + 1) * scale):
                        if 0 <= x < w and 0 <= y < h:
                            buf[y * w + x] = max(buf[y * w + x], ink)


def ink_box(font, s):
    """The inked part of s in font pixels: (left, top, right, bottom),
    right and bottom exclusive."""
    xs, ys = [], []
    for k, ch in enumerate(s):
        for r in range(8):
            for c in range(6):
                if font[ord(ch)][r] & (0x8000 >> c):
                    xs.append(k * 6 + c)
                    ys.append(r)
    return min(xs), min(ys), max(xs) + 1, max(ys) + 1


def platform(font):
    w, h = PLAT_W, PLAT_H
    buf = [0] * (w * h)
    cw, ch = 6 * MAP_SCALE, 8 * MAP_SCALE
    mx = (w - max(len(r) for r in MAP) * cw) // 2
    my = (h - len(MAP) * ch) // 2
    for i, row in enumerate(MAP):
        text(buf, w, h, font, mx, my + i * ch, row, MAP_SCALE, MAP_INK)
    # The title, centred on its ink, on a clear plate.
    l, t, r, b = ink_box(font, TITLE)
    tx = (w - (r - l) * TITLE_SCALE) // 2 - l * TITLE_SCALE
    ty = (h - (b - t) * TITLE_SCALE) // 2 - t * TITLE_SCALE
    for y in range(ty + t * TITLE_SCALE - PLATE, ty + b * TITLE_SCALE + PLATE):
        for x in range(tx + l * TITLE_SCALE - PLATE,
                       tx + r * TITLE_SCALE + PLATE):
            if 0 <= x < w and 0 <= y < h:
                buf[y * w + x] = 0
    text(buf, w, h, font, tx, ty, TITLE, TITLE_SCALE, TITLE_INK)
    return buf, w, h


# The icon, on an 18x18 grid: a heater shield, straight-sided, then
# narrowing to a point, filled, with an '@' cut out. The font's '@' is too
# small to read at this size, so the icon has its own.
SHIELD = [
    "..................",
    "..##############..",
    "..##############..",
    "..##############..",
    "..##############..",
    "..##############..",
    "..##############..",
    "..##############..",
    "..##############..",
    "..##############..",
    "...############...",
    "...############...",
    "....##########....",
    ".....########.....",
    "......######......",
    ".......####.......",
    "........##........",
    "..................",
]


AT = [
    "..####..",
    ".#....#.",
    "#..###.#",
    "#.#..#.#",
    "#.#..#.#",
    "#..####.",
    ".#......",
    "..####..",
]


def icon(font):
    grid = [list(row) for row in SHIELD]
    for y, row in enumerate(AT):
        for x, c in enumerate(row):
            if c == "#":
                grid[3 + y][5 + x] = "."
    px = []
    for y in range(ICON):
        for x in range(ICON):
            px.append(0xFF if grid[y // 2][x // 2] == "#" else 0)
    return px, ICON, ICON


def to_bin(px, w, h):
    """Rotate 90 degrees counter-clockwise and pack as 16-bit big-endian
    words, the ink in the upper byte."""
    out = bytearray()
    for y in range(w):              # rotated image is h wide, w tall
        sx = w - 1 - y
        for x in range(h):
            out += struct.pack(">H", px[x * w + sx] << 8)
    return bytes(out)


def to_png(px, w, h):
    px = [255 - v for v in px]          # ink to brightness
    raw = b"".join(b"\0" + bytes(px[y * w:(y + 1) * w]) for y in range(h))
    chunk = lambda t, d: (struct.pack(">I", len(d)) + t + d +
                          struct.pack(">I", zlib.crc32(t + d) & 0xFFFFFFFF))
    return (b"\x89PNG\r\n\x1a\n"
            + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 0, 0, 0, 0))
            + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))


def main():
    if len(sys.argv) < 4 or sys.argv[1] not in ("platform", "icon"):
        sys.exit(__doc__)
    font = load_font(sys.argv[2])
    px, w, h = (platform if sys.argv[1] == "platform" else icon)(font)
    open(sys.argv[3], "wb").write(to_bin(px, w, h))
    if len(sys.argv) > 4:
        open(sys.argv[4], "wb").write(to_png(px, w, h))


if __name__ == "__main__":
    main()
