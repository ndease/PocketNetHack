/*
 * hal.h - hardware abstraction layer for PocketNetHack.
 *
 * Two implementations exist:
 *   hal-sdl.c    desktop simulator (SDL2): window, keyboard and gamepad
 *   hal-ofos.c   the Analogue Pocket, as a program on openfpgaOS
 *
 * Everything above this layer (the NetHack window port and controls) is
 * shared, so the control scheme can be developed and tested on a desktop.
 */
#ifndef POCKET_HAL_H
#define POCKET_HAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Output resolution: openfpgaOS's 320x240 video mode. */
#define POCKET_FB_W 320
#define POCKET_FB_H 240

/*
 * Button bits. These match the Pocket's controller key bits (APF CONTn_KEY),
 * which openfpgaOS's OF_BTN_* also use, so the Pocket HAL can pass them
 * straight through.
 */
#define PB_UP     (1u << 0)
#define PB_DOWN   (1u << 1)
#define PB_LEFT   (1u << 2)
#define PB_RIGHT  (1u << 3)
#define PB_A      (1u << 4)
#define PB_B      (1u << 5)
#define PB_X      (1u << 6)
#define PB_Y      (1u << 7)
#define PB_L      (1u << 8)
#define PB_R      (1u << 9)
#define PB_SELECT (1u << 14)
#define PB_START  (1u << 15)

#define PB_DPAD (PB_UP | PB_DOWN | PB_LEFT | PB_RIGHT)
#define PB_ALL  (PB_DPAD | PB_A | PB_B | PB_X | PB_Y | PB_L | PB_R | \
                 PB_SELECT | PB_START)

/* Initialise video/input. Returns false on failure. */
bool hal_init(void);
void hal_shutdown(void);

/* RGB565 buffer of POCKET_FB_W * POCKET_FB_H pixels to draw the next frame
 * in. It may be a different buffer each frame, with old contents, so every
 * pixel must be drawn before hal_present. */
uint16_t *hal_framebuffer(void);

/* Show the framebuffer (copy/flip, wait for vblank where relevant). */
void hal_present(void);

/* Pump platform events and return the currently held buttons (PB_*). */
uint32_t hal_buttons(void);

/* Milliseconds since start; wraps after ~49 days. */
uint32_t hal_ticks_ms(void);

/* Sleep/idle for roughly this many milliseconds. */
void hal_sleep_ms(uint32_t ms);

/* True once the platform asked us to exit (window closed etc). */
bool hal_quit_requested(void);

/* Wall-clock time in seconds since 1970, or 0 if there is no clock. */
uint32_t hal_unix_time(void);

/*
 * Storage. The game runs on the RAM file system in vfs.h; the platform only
 * supplies two blobs in the .pak format (tools/mkpak.py):
 */

/* The game-data archive (NetHack's playground files). NULL if missing. */
const void *hal_game_data(size_t *len);

/* The last committed save image, or NULL if there is none yet. Files are
 * read from it in place, so it must stay valid and unchanged until exit
 * (in particular, hal_save_commit must not write over it). */
const void *hal_save_data(size_t *len);

/* The largest save image: one openfpgaOS save slot (data.json). */
#define HAL_SAVE_MAX (256u << 10)

/* Store a new save image (saves, scores, prefs). False if it failed,
 * including when it is over HAL_SAVE_MAX. */
bool hal_save_commit(const void *data, size_t len);

static inline uint16_t rgb565(uint8_t r, uint8_t g, uint8_t b)
{
	return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

#endif
