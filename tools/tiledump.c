/*
 * tiledump: write NetHack's tiles as raw 16x16 RGB, in tile-number order.
 *
 * Runs on the build machine. It reads the tile text files with NetHack's
 * own reader (win/share/tiletext.c) in the order tile2bmp uses: monsters,
 * objects, other, then the monsters again in grey for the statues. That
 * matches the tile numbers tilemap writes into tile.c.
 *
 * usage: tiledump monsters.txt objects.txt other.txt out.rgb
 *
 * Copyright (c) 2026 PocketNetHack contributors. NetHack General Public
 * License; see LICENSE.
 */
#include "config.h"
#include "tile.h"

extern void monst_globals_init(void);
extern void objects_globals_init(void);

int main(int argc, char **argv)
{
	pixel tile[TILE_Y][TILE_X];
	FILE *out;
	int pass, n = 0, x, y;

	if (argc != 5) {
		fprintf(stderr, "usage: %s monsters.txt objects.txt other.txt out.rgb\n",
		        argv[0]);
		return 1;
	}
	objects_globals_init();
	monst_globals_init();
	if (!(out = fopen(argv[4], "wb"))) {
		perror(argv[4]);
		return 1;
	}
	for (pass = 0; pass < 4; pass++) {
		if (!fopen_text_file(argv[1 + pass % 3], RDTMODE))
			return 1;
		set_grayscale(pass == 3);
		while (read_text_tile(tile)) {
			for (y = 0; y < TILE_Y; y++)
				for (x = 0; x < TILE_X; x++) {
					fputc(tile[y][x].r, out);
					fputc(tile[y][x].g, out);
					fputc(tile[y][x].b, out);
				}
			n++;
		}
		(void) fclose_text_file();
	}
	if (fclose(out))
		return 1;
	fprintf(stderr, "tiledump: %d tiles\n", n);
	return 0;
}
