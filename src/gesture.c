/*
 * gesture.c - the gesture recogniser: raw buttons over time to gestures.
 * See gesture.h. Pure C with no NetHack dependency (tests/test_gesture.c).
 */
#include "gesture.h"
#include "hal.h"

#include <string.h>

/* --- gesture recogniser ---------------------------------------------- */

void pk_rec_init(struct pk_recognizer *r)
{
	memset(r, 0, sizeof(*r));
	r->chord_ms = PK_CHORD_MS;
	r->hold_ms = PK_HOLD_MS;
	r->repeat_delay_ms = PK_REPEAT_DELAY_MS;
	r->repeat_rate_ms = PK_REPEAT_RATE_MS;
}

void pk_rec_configure(struct pk_recognizer *r, uint32_t mod_mask,
                      uint32_t hold_mask)
{
	r->mod_mask = mod_mask & ~PB_DPAD;
	r->hold_mask = hold_mask & ~PB_DPAD;
}

int pk_dpad_to_dir(uint32_t bits)
{
	int dx = 0, dy = 0;
	if (bits & PB_UP) dy--;
	if (bits & PB_DOWN) dy++;
	if (bits & PB_LEFT) dx--;
	if (bits & PB_RIGHT) dx++;
	/* keypad layout: 7 8 9 / 4 5 6 / 1 2 3 */
	return 5 + dx - 3 * dy;
}

static bool dir_is_diagonal(int d)
{
	return d == 1 || d == 3 || d == 7 || d == 9;
}

static int bit_index(uint32_t b)
{
	int i = 0;
	while (b > 1) { b >>= 1; i++; }
	return i;
}

#define EMIT(...) do { \
	if (n < max) { struct pk_gesture g_ = { __VA_ARGS__ }; out[n++] = g_; } \
} while (0)

static int emit_dir(struct pk_recognizer *r, uint32_t now, uint32_t held,
                    int dir, bool repeat, struct pk_gesture *out, int n,
                    int max)
{
	uint32_t mods = held & r->mod_mask;
	EMIT(.type = PK_G_DIR, .dir = dir, .mods = mods, .repeat = repeat);
	/* Using a modifier with the D-pad means it must not also tap. */
	r->consumed |= mods;
	r->dpad_dir = dir;
	r->next_repeat = now + (repeat ? r->repeat_rate_ms : r->repeat_delay_ms);
	return n;
}

int pk_rec_update(struct pk_recognizer *r, uint32_t buttons, uint32_t now,
                  struct pk_gesture *out, int max)
{
	int n = 0;
	uint32_t pressed = buttons & ~r->prev;
	uint32_t released = r->prev & ~buttons;
	uint32_t deferred = r->mod_mask | r->hold_mask;
	uint32_t b;

	for (b = 1; b; b <<= 1)
		if (pressed & b) r->press_time[bit_index(b)] = now;

	/* Ordinary buttons fire immediately on press. */
	for (b = 1; b; b <<= 1) {
		uint32_t mods;
		if (!(pressed & b) || (b & PB_DPAD)) continue;
		if (b & deferred) {
			r->consumed &= ~b;
			continue;
		}
		mods = buttons & r->mod_mask & ~b;
		EMIT(.type = PK_G_TAP, .button = b, .mods = mods);
		r->consumed |= mods;
	}

	/* Deferred buttons tap on release unless used as a modifier/hold. */
	for (b = 1; b; b <<= 1) {
		uint32_t mods;
		if (!(released & b) || !(b & deferred) || (b & PB_DPAD)) continue;
		/* A long, unused press of a modifier is a "peek" at its layer
		 * (the hint bar shows it), not a tap. */
		if (!(r->consumed & b) &&
		    now - r->press_time[bit_index(b)] < r->hold_ms) {
			mods = buttons & r->mod_mask & ~b;
			EMIT(.type = PK_G_TAP, .button = b, .mods = mods);
			r->consumed |= mods;
		}
		r->consumed &= ~b;
	}

	/* Holds. */
	for (b = 1; b; b <<= 1) {
		uint32_t mods;
		if (!(buttons & b & r->hold_mask) || (r->consumed & b)) continue;
		if (now - r->press_time[bit_index(b)] < r->hold_ms) continue;
		mods = buttons & r->mod_mask & ~b;
		EMIT(.type = PK_G_HOLD, .button = b, .mods = mods);
		r->consumed |= b | mods;
	}

	/* D-pad: chords, releases and repeat. */
	{
		uint32_t d = buttons & PB_DPAD;
		uint32_t prev_d = r->prev & PB_DPAD;

		if (d != prev_d) {
			if (!d) {
				/* A quick tap released inside the chord window. */
				if (r->dpad_pending) {
					int dir = pk_dpad_to_dir(r->dpad_pending);
					if (dir != 5)
						n = emit_dir(r, now, r->prev, dir, false, out, n, max);
				}
				r->dpad_pending = 0;
				r->dpad_emitted = 0;
				r->dpad_dir = 0;
			} else if (r->dpad_emitted && !(d & ~r->dpad_emitted)) {
				/* Let go of half a diagonal: keep repeating, no new step. */
				int dir = pk_dpad_to_dir(d);
				r->dpad_pending = 0;
				r->dpad_emitted = d;
				r->dpad_dir = (dir == 5) ? 0 : dir;
				r->next_repeat = now + r->repeat_delay_ms;
			} else {
				int dir = pk_dpad_to_dir(d);
				if (dir_is_diagonal(dir)) {
					n = emit_dir(r, now, buttons, dir, false, out, n, max);
					r->dpad_pending = 0;
					r->dpad_emitted = d;
				} else {
					if (!r->dpad_pending) r->dpad_pending_since = now;
					r->dpad_pending = d;
					r->dpad_dir = 0;
				}
			}
		}

		if (r->dpad_pending && now - r->dpad_pending_since >= r->chord_ms) {
			int dir = pk_dpad_to_dir(r->dpad_pending);
			if (dir != 5)
				n = emit_dir(r, now, buttons, dir, false, out, n, max);
			r->dpad_emitted = r->dpad_pending;
			r->dpad_pending = 0;
		}

		if (d && !r->dpad_pending && r->dpad_dir &&
		    (int32_t)(now - r->next_repeat) >= 0)
			n = emit_dir(r, now, buttons, r->dpad_dir, true, out, n, max);
	}

	r->prev = buttons;
	return n;
}

