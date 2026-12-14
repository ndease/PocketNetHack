/*
 * win-pocket.h - the Pocket's NetHack window port (win-pocket.c).
 *
 * NetHack picks window ports from a fixed table in its windows.c. We build
 * it with SHIM_GRAPHICS, which reserves a slot for an externally supplied
 * `shim_procs`, and supply our own procs there (named "pocket"), so no
 * NetHack source needs changing.
 */
#ifndef POCKET_WIN_POCKET_H
#define POCKET_WIN_POCKET_H

/* Show a fatal error and wait for a button (before exiting). */
void win_pocket_fatal(const char *msg);

/* The game is over: say so and wait for A before a new game starts. */
void win_pocket_game_over(void);

/* The name offered when asking for one (the last character's), or "". */
extern char win_pocket_default_name[];

#endif
