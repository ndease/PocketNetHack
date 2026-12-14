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

#endif
