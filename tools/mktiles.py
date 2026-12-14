#!/usr/bin/env python3
"""Pack NetHack's tiles for /lib/tiles.

usage: mktiles.py tiles.rgb out

tiles.rgb is tiledump's output: 16x16 RGB tiles in NetHack's tile-number
order. The output is one palette and an 8-bit colour index per pixel:

    "NHTILE1\\0"            magic
    u16 ntiles, u16 ncolors (little-endian)
    ncolors x (r, g, b)
    ntiles x 256 indices   rows top to bottom

Colour 0 is the tiles' background, (71, 108, 108) in NetHack's files,
drawn as black on the Pocket.

Copyright (c) 2026 PocketNetHack contributors. NetHack General Public
License; see LICENSE.
"""
import struct
import sys

TILE = 16
BACKGROUND = (71, 108, 108)


def main():
    src, out = sys.argv[1], sys.argv[2]
    data = open(src, 'rb').read()
    size = TILE * TILE * 3
    if not data or len(data) % size:
        sys.exit('%s: not a whole number of tiles' % src)
    palette = [(0, 0, 0)]
    index = {BACKGROUND: 0}
    pixels = bytearray()
    for o in range(0, len(data), 3):
        rgb = tuple(data[o:o + 3])
        if rgb not in index:
            if len(palette) == 256:
                sys.exit('more than 256 colours')
            index[rgb] = len(palette)
            palette.append(rgb)
        pixels.append(index[rgb])
    with open(out, 'wb') as f:
        f.write(b'NHTILE1\0')
        f.write(struct.pack('<HH', len(data) // size, len(palette)))
        for rgb in palette:
            f.write(bytes(rgb))
        f.write(pixels)
    print('%s: %d tiles, %d colours' % (out, len(data) // size, len(palette)))


if __name__ == '__main__':
    main()
