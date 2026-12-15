/*
 * hal-sdl.c - desktop simulator HAL (SDL2).
 *
 * Shows the framebuffer (320x240) scaled up in a window and maps a keyboard
 * or any SDL game controller onto the Pocket's buttons. Only Pocket buttons
 * reach the game: the point of the simulator is to play exactly as you
 * would on the handheld.
 *
 * Keyboard (SNES-emulator style):
 *   Arrows      D-pad          X  A        Z  B
 *   S           X              A  Y
 *   Q           L              W  R
 *   Enter       Start          Right Shift / Backspace  Select
 *   F12         save a screenshot (pocket-shot.bmp)
 *   Escape      quit the simulator (saves first)
 *
 * Storage: the game data archive is read from build/game.pak (POCKET_DATA)
 * and the save image from/to run/save.pak (POCKET_SAVE), standing in for
 * the Pocket's data slots.
 */
#include "hal.h"
#include "script.h"

#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef __APPLE__
#include <malloc/malloc.h>
#endif

#ifndef POCKET_SCALE
#define POCKET_SCALE 3
#endif

static SDL_Window *window;
static SDL_Renderer *renderer;
static SDL_Texture *texture;
static SDL_GameController *pad;
static uint16_t framebuffer[POCKET_FB_W * POCKET_FB_H];
static uint32_t key_buttons, pad_buttons;
static bool quit_requested;
static void *game_data, *save_data;
static size_t game_len, save_len;
static const char *save_file;


static uint32_t key_to_button(SDL_Keycode k)
{
	switch (k) {
	case SDLK_UP: return PB_UP;
	case SDLK_DOWN: return PB_DOWN;
	case SDLK_LEFT: return PB_LEFT;
	case SDLK_RIGHT: return PB_RIGHT;
	case SDLK_x: return PB_A;
	case SDLK_z: return PB_B;
	case SDLK_s: return PB_X;
	case SDLK_a: return PB_Y;
	case SDLK_q: return PB_L;
	case SDLK_w: return PB_R;
	case SDLK_RETURN: return PB_START;
	case SDLK_RSHIFT:
	case SDLK_BACKSPACE: return PB_SELECT;
	default: return 0;
	}
}

static uint32_t pad_to_button(Uint8 b)
{
	/* SDL uses Xbox naming by position; the Pocket's A is on the right
	 * (Nintendo layout), so map by position, not by label. */
	switch (b) {
	case SDL_CONTROLLER_BUTTON_DPAD_UP: return PB_UP;
	case SDL_CONTROLLER_BUTTON_DPAD_DOWN: return PB_DOWN;
	case SDL_CONTROLLER_BUTTON_DPAD_LEFT: return PB_LEFT;
	case SDL_CONTROLLER_BUTTON_DPAD_RIGHT: return PB_RIGHT;
	case SDL_CONTROLLER_BUTTON_B: return PB_A;   /* right face button */
	case SDL_CONTROLLER_BUTTON_A: return PB_B;   /* bottom */
	case SDL_CONTROLLER_BUTTON_Y: return PB_X;   /* top */
	case SDL_CONTROLLER_BUTTON_X: return PB_Y;   /* left */
	case SDL_CONTROLLER_BUTTON_LEFTSHOULDER: return PB_L;
	case SDL_CONTROLLER_BUTTON_RIGHTSHOULDER: return PB_R;
	case SDL_CONTROLLER_BUTTON_BACK: return PB_SELECT;
	case SDL_CONTROLLER_BUTTON_START: return PB_START;
	default: return 0;
	}
}

/* Read a whole file into a new buffer (stands in for an APF data slot). */
static void *slurp(const char *name, size_t *len)
{
	FILE *f = fopen(name, "rb");
	void *buf = NULL;
	long size;

	*len = 0;
	if (!f) return NULL;
	if (fseek(f, 0, SEEK_END) == 0 && (size = ftell(f)) > 0
			&& fseek(f, 0, SEEK_SET) == 0 && (buf = malloc((size_t)size))) {
		if (fread(buf, 1, (size_t)size, f) == (size_t)size) {
			*len = (size_t)size;
		} else {
			free(buf);
			buf = NULL;
		}
	}
	fclose(f);
	return buf;
}

bool hal_init(void)
{
	const char *env;
	int flags = 0;

	env = getenv("POCKET_DATA");
	game_data = slurp(env ? env : "build/game.pak", &game_len);
	save_file = getenv("POCKET_SAVE");
	if (!save_file) save_file = "run/save.pak";
	save_data = slurp(save_file, &save_len);

	env = getenv("POCKET_SCRIPT");
	if (env) {
		pk_script_open(env);
	}
	if (getenv("POCKET_HEADLESS")) {
		SDL_setenv("SDL_VIDEODRIVER", "dummy", 1);
		flags = SDL_WINDOW_HIDDEN;
	}

	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) {
		fprintf(stderr, "SDL_Init: %s\n", SDL_GetError());
		return false;
	}
	window = SDL_CreateWindow("PocketNetHack (simulator)",
	                          SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
	                          POCKET_FB_W * POCKET_SCALE,
	                          POCKET_FB_H * POCKET_SCALE,
	                          flags | SDL_WINDOW_RESIZABLE);
	if (!window) {
		fprintf(stderr, "SDL_CreateWindow: %s\n", SDL_GetError());
		return false;
	}
	renderer = SDL_CreateRenderer(window, -1, 0);
	if (!renderer) renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
	if (!renderer) {
		fprintf(stderr, "SDL_CreateRenderer: %s\n", SDL_GetError());
		return false;
	}
	SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
	SDL_RenderSetLogicalSize(renderer, POCKET_FB_W, POCKET_FB_H);
	SDL_RenderSetIntegerScale(renderer, SDL_TRUE);
	texture = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGB565,
	                            SDL_TEXTUREACCESS_STREAMING,
	                            POCKET_FB_W, POCKET_FB_H);
	return texture != NULL;
}

void hal_shutdown(void)
{
#ifdef __APPLE__
	if (getenv("POCKET_MEMSTATS")) {
		/* Peak heap use: what the Pocket's SDRAM must hold. */
		malloc_statistics_t st;
		malloc_zone_statistics(NULL, &st);
		fprintf(stderr, "heap: in use %zu KB, peak %zu KB\n",
		        st.size_in_use / 1024, st.max_size_in_use / 1024);
	}
#endif
	if (pad) SDL_GameControllerClose(pad);
	if (texture) SDL_DestroyTexture(texture);
	if (renderer) SDL_DestroyRenderer(renderer);
	if (window) SDL_DestroyWindow(window);
	SDL_Quit();
}

uint16_t *hal_framebuffer(void)
{
	return framebuffer;
}

static void screenshot(const char *name)
{
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormatFrom(
		framebuffer, POCKET_FB_W, POCKET_FB_H, 16, POCKET_FB_W * 2,
		SDL_PIXELFORMAT_RGB565);
	if (s) {
		SDL_SaveBMP(s, name);
		SDL_FreeSurface(s);
	}
}

void hal_present(void)
{
	SDL_UpdateTexture(texture, NULL, framebuffer, POCKET_FB_W * 2);
	SDL_RenderClear(renderer);
	SDL_RenderCopy(renderer, texture, NULL, NULL);
	SDL_RenderPresent(renderer);
}

static void script_shot(const char *name)
{
	hal_present();
	screenshot(name);
}

uint32_t hal_buttons(void)
{
	SDL_Event ev;

	while (SDL_PollEvent(&ev)) {
		switch (ev.type) {
		case SDL_QUIT:
			quit_requested = true;
			break;
		case SDL_KEYDOWN:
			if (ev.key.keysym.sym == SDLK_ESCAPE) quit_requested = true;
			if (ev.key.keysym.sym == SDLK_F12) screenshot("pocket-shot.bmp");
			key_buttons |= key_to_button(ev.key.keysym.sym);
			break;
		case SDL_KEYUP:
			key_buttons &= ~key_to_button(ev.key.keysym.sym);
			break;
		case SDL_CONTROLLERDEVICEADDED:
			if (!pad) pad = SDL_GameControllerOpen(ev.cdevice.which);
			break;
		case SDL_CONTROLLERBUTTONDOWN:
			pad_buttons |= pad_to_button(ev.cbutton.button);
			break;
		case SDL_CONTROLLERBUTTONUP:
			pad_buttons &= ~pad_to_button(ev.cbutton.button);
			break;
		case SDL_WINDOWEVENT:
			if (ev.window.event == SDL_WINDOWEVENT_EXPOSED) hal_present();
			break;
		}
	}
	return key_buttons | pad_buttons
		| pk_script_buttons(SDL_GetTicks(), &quit_requested, script_shot);
}

uint32_t hal_ticks_ms(void)
{
	return SDL_GetTicks();
}

void hal_sleep_ms(uint32_t ms)
{
	SDL_Delay(ms);
}

bool hal_quit_requested(void)
{
	return quit_requested;
}

uint32_t hal_unix_time(void)
{
	return (uint32_t)time(NULL);
}

const void *hal_game_data(size_t *len)
{
	*len = game_len;
	return game_data;
}

const void *hal_save_data(size_t *len)
{
	*len = save_len;
	return save_data;
}

/* Write next to the old image and rename over it, so a crash mid-write
 * never loses the previous save. The old image stays in memory, where the
 * file system may still be reading from it. */
bool hal_save_commit(const void *data, size_t len)
{
	char tmp[1024];
	FILE *f;
	bool ok;

	/* The Pocket's limit, so the simulator fails where the Pocket would;
	 * POCKET_SAVE_MAX lowers it, to test what a player sees then. */
	const char *max_env = getenv("POCKET_SAVE_MAX");
	size_t max = max_env ? (size_t)strtoul(max_env, NULL, 10) : HAL_SAVE_MAX;

	if (len > max) {
		fprintf(stderr, "save image is %u bytes, over the %u byte slot\n",
		        (unsigned)len, (unsigned)max);
		return false;
	}
	snprintf(tmp, sizeof(tmp), "%s.tmp", save_file);
	f = fopen(tmp, "wb");
	if (!f) return false;
	ok = fwrite(data, 1, len, f) == len;
	ok = (fclose(f) == 0) && ok;
	if (ok) ok = rename(tmp, save_file) == 0;
	if (!ok) remove(tmp);
	return ok;
}
