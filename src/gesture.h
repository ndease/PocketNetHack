/*
 * gesture.h - the gesture recogniser (pure logic, no NetHack).
 *
 * Turns the raw button bitmask over time into gestures: 8-way directions
 * (diagonals from two-button chords on the D-pad, with auto-repeat), taps
 * and holds. Buttons can be declared "modifiers" for the current context:
 * they then fire on release (as a tap) only if nothing else was pressed
 * while they were held, and are reported in the `mods` of any gesture made
 * while they are down.
 *
 * The window port (win-pocket.c) decides what a gesture means for what
 * NetHack is asking. Keeping this layer free of NetHack makes it
 * unit-testable on any host (tests/test_gesture.c).
 */
#ifndef POCKET_GESTURE_H
#define POCKET_GESTURE_H

#include <stdbool.h>
#include <stdint.h>

/* Timing defaults (milliseconds). */
#define PK_CHORD_MS        70   /* window to turn two D-pad presses into a diagonal */
#define PK_HOLD_MS        450   /* press length that counts as a hold */
/* Held-direction walking: about 14 steps a second, close to a keyboard's
 * auto-repeat. Repeats are only made while the game waits for input, so a
 * slow turn never queues extra steps to run on after release. */
#define PK_REPEAT_DELAY_MS 250  /* first auto-repeat of a held direction */
#define PK_REPEAT_RATE_MS   70  /* subsequent auto-repeats */

enum pk_gesture_type { PK_G_NONE = 0, PK_G_DIR, PK_G_TAP, PK_G_HOLD };

struct pk_gesture {
	enum pk_gesture_type type;
	int dir;          /* PK_G_DIR: keypad direction 1-9 (never 5) */
	uint32_t button;  /* PK_G_TAP / PK_G_HOLD: one PB_* bit */
	uint32_t mods;    /* modifier buttons held when the gesture happened */
	bool repeat;      /* PK_G_DIR produced by auto-repeat */
};

struct pk_recognizer {
	/* configuration */
	uint32_t mod_mask;   /* buttons acting as modifiers (fire on release) */
	uint32_t hold_mask;  /* buttons that produce PK_G_HOLD */
	uint32_t chord_ms, hold_ms, repeat_delay_ms, repeat_rate_ms;

	/* state */
	uint32_t prev;            /* buttons held at last update */
	uint32_t press_time[16];  /* when each button went down */
	uint32_t consumed;        /* deferred buttons that must not tap on release */
	uint32_t dpad_pending;    /* set awaiting the chord window, 0 if none */
	uint32_t dpad_pending_since;
	uint32_t dpad_emitted;    /* set last emitted as a direction */
	int dpad_dir;             /* direction for auto-repeat, 0 if none */
	uint32_t next_repeat;
};

void pk_rec_init(struct pk_recognizer *r);

/* Change which buttons are modifiers / holdable (e.g. on context change). */
void pk_rec_configure(struct pk_recognizer *r, uint32_t mod_mask,
                      uint32_t hold_mask);

/*
 * Feed the current button state. Writes up to `max` gestures to `out` and
 * returns how many. Call regularly (every frame / poll) even if nothing
 * changed, so that chord windows, holds and repeats are timed.
 */
int pk_rec_update(struct pk_recognizer *r, uint32_t buttons, uint32_t now,
                  struct pk_gesture *out, int max);

/* Keypad direction (1-9, 5 = none) for a D-pad bit set. */
int pk_dpad_to_dir(uint32_t bits);

#endif
