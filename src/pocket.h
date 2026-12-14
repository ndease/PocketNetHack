/*
 * pocket.h - shared declarations for the PocketNetHack frontend.
 *
 * Kept free of NetHack's headers so either side can include it.
 */
#ifndef POCKET_H
#define POCKET_H

#include <stdbool.h>
#include <stdint.h>

#include "font.h"

/* The screen: an 80x29 grid of 4x8 cells (a 3x5 font) over an 8 pixel
 * hint bar, on openfpgaOS's 320x240 video mode. */
#define CELL_W 4
#define CELL_H 8
#define HINT_H 8
#define TERM_COLS 80
#define TERM_ROWS 29

/* --- pocket-main.c --- */

/* Store the save image if /user changed since the last call. */
void pocket_persist(void);

/* A seed for NetHack's random numbers. */
unsigned long pocket_random_seed(void);

/* Messages for the developer (stderr in the simulator). */
void pocket_log(const char *fmt, ...);

/* Show a fatal error on screen, wait for a button, and exit. */
void pocket_fatal(const char *msg) __attribute__((noreturn));

/*
 * NetHack's end.c is compiled with -Dexit=pocket_exit (see the Makefile),
 * so the exit() that ends a game comes here. When a game is over (death,
 * quit, escape, ascension) we start a new one instead of returning to the
 * openfpgaOS screen; any other exit (after saving) really exits.
 */
void pocket_exit(int status) __attribute__((noreturn));

#endif
