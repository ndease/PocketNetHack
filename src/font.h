#ifndef POCKET_FONT_H
#define POCKET_FONT_H

#include <stdint.h>

/* Bitmap font: 256 glyphs of `height` rows; bit 15 is the leftmost pixel. */
struct pocket_font {
	int width;
	int height;
	const uint16_t *bits;
};

/* All drawn for this project (tools/mkfont*.py). */
extern const struct pocket_font font_4x8;   /* 3x5 glyphs: the terminal */
extern const struct pocket_font font_6x8;   /* 5x7 glyphs: map zoom 1 */
extern const struct pocket_font font_11x16; /* font_6x8 at 2x */

#endif
