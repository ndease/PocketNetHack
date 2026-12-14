/*
 * hal-ofos.c - platform layer for openfpgaOS on the Analogue Pocket.
 *
 * openfpgaOS (github.com/openfpgaOS) is a prebuilt Pocket core with a small
 * kernel: apps are static ELFs linked against its bundled musl, and reach
 * video, input and files through the SDK's of_*.h wrappers or plain POSIX
 * calls. Its video mode is 320x240, as POCKET_FB_W/H say.
 *
 * Storage follows the SDK's conventions:
 *  - the game data archive is an ordinary data file (instance slot 4),
 *    read with fopen/fread;
 *  - the save image lives in a nonvolatile save slot (instance slot 10,
 *    256 KB), written with fopen/fwrite and committed by the kernel through
 *    the APF bridge on fclose. The firmware writes the slot back to the SD
 *    card. The slot keeps stale bytes past our image, so its length comes
 *    from the .pak header (vfs_pak_size), never from the file size.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "of.h"

#include "hal.h"
#include "vfs.h"

/* File names from the instance JSON (pkg/openfpgaos); 23 characters max. */
#define GAME_DATA_FILE "pocketnethack.pak"
#define SAVE_FILE      "pocketnethack.sav"
#define GAME_DATA_MAX  (8u << 20)
#define SAVE_MAX       (256u << 10)   /* one SDK save slot */

/* Frames shown so far. The SDK's qsim simulator reads it by name
 * (frame_symbol) to know when to take a screenshot. */
volatile uint32_t pk_frames;

bool hal_init(void)
{
	of_video_mode_t mode = { POCKET_FB_W, POCKET_FB_H, 0,
	                         OF_VIDEO_MODE_RGB565, 0 };

	of_video_init();
	if (of_video_set_mode(&mode) != 0)
		of_video_set_color_mode(OF_VIDEO_MODE_RGB565);
	return true;
}

void hal_shutdown(void)
{
}

/* The renderer redraws every pixel of each frame, so it draws straight
 * into the kernel's back buffer; whatever that buffer held is overwritten. */
uint16_t *hal_framebuffer(void)
{
	return of_video_surface16();
}

/* The kernel's flip cleans the D-cache over the buffer it shows. */
void hal_present(void)
{
	of_video_flip();
	pk_frames++;
}

/* OF_BTN_* uses the same bit layout as our PB_* (APF CONTn_KEY). */
uint32_t hal_buttons(void)
{
	of_input_poll_p0();
	return _of_input_p0.buttons & PB_ALL;
}

uint32_t hal_ticks_ms(void)
{
	return of_time_ms();
}

void hal_sleep_ms(uint32_t ms)
{
	usleep(ms * 1000u);
}

bool hal_quit_requested(void)
{
	return false;
}

uint32_t hal_unix_time(void)
{
	time_t t = time(NULL);
	/* Before 2020: no real-time clock was set. */
	return t > 1577836800 ? (uint32_t)t : 0;
}

/* ------------------------------------------------------------------ */
/* Storage */

/* A file read whole into a new heap buffer, if it holds a .pak archive. */
static void *read_pak_file(const char *name, size_t max, size_t *len)
{
	FILE *f = fopen(name, "rb");
	char *buf;
	size_t n = 0, got;

	*len = 0;
	if (!f) return NULL;
	buf = malloc(max);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	while (n < max && (got = fread(buf + n, 1, max - n, f)) > 0)
		n += got;
	fclose(f);
	*len = vfs_pak_size(buf, n);
	if (*len == 0) {
		free(buf);
		return NULL;
	}
	{
		void *shrunk = realloc(buf, *len);
		return shrunk ? shrunk : buf;
	}
}

/* Both buffers stay allocated for the whole run (vfs reads them in place). */
const void *hal_game_data(size_t *len)
{
	return read_pak_file(GAME_DATA_FILE, GAME_DATA_MAX, len);
}

const void *hal_save_data(size_t *len)
{
	return read_pak_file(SAVE_FILE, SAVE_MAX, len);
}

bool hal_save_commit(const void *data, size_t len)
{
	FILE *f;
	bool ok;

	if (len > SAVE_MAX) {
		fprintf(stderr, "save image is %u bytes, over the %u byte slot\n",
		        (unsigned)len, (unsigned)SAVE_MAX);
		return false;
	}
	f = fopen(SAVE_FILE, "wb");
	if (!f) return false;
	ok = fwrite(data, 1, len, f) == len;
	return fclose(f) == 0 && ok;
}
