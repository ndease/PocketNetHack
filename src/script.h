/*
 * script.h - scripted button input, used by the simulator.
 *
 * Script lines: "<buttons> <ms>" holds the named buttons (comma separated,
 * e.g. "a", "l,up", "none") for that long; "shot <file>" saves a
 * screenshot; "quit" ends the run. Lines starting with '#' are comments.
 */
#ifndef POCKET_SCRIPT_H
#define POCKET_SCRIPT_H

#include <stdbool.h>
#include <stdint.h>

/* Open a script file; false (with a message on stderr) if it can't be. */
bool pk_script_open(const char *path);

/* Buttons the script holds at time 'now' (ms). Runs any "shot" lines
 * through 'shot' and sets *quit on "quit". 0 once the script has ended. */
uint32_t pk_script_buttons(uint32_t now, bool *quit,
                           void (*shot)(const char *file));

#endif
