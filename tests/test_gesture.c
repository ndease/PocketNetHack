/*
 * Unit tests for the gesture recogniser. Build and run with `make test`.
 */
#include <stdio.h>
#include <string.h>

#include "gesture.h"
#include "hal.h"

static int failures, checks;

#define CHECK(cond) do { \
	checks++; \
	if (!(cond)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

/* Drive the recogniser: hold `buttons` from time t0 to t1 in 5ms steps,
 * collecting gestures. */
static int run(struct pk_recognizer *r, uint32_t buttons, uint32_t t0,
               uint32_t t1, struct pk_gesture *out, int max)
{
	int n = 0;
	uint32_t t;
	for (t = t0; t < t1; t += 5)
		n += pk_rec_update(r, buttons, t, out + n, max - n);
	return n;
}

/* The map's configuration: L, B and X are modifiers, R and Select hold. */
#define MAP_MODS  (PB_L | PB_B | PB_X)
#define MAP_HOLDS (PB_R | PB_SELECT)

static struct pk_recognizer fresh(uint32_t mods, uint32_t holds)
{
	struct pk_recognizer r;
	pk_rec_init(&r);
	pk_rec_configure(&r, mods, holds);
	return r;
}

static void test_cardinal_tap(void)
{
	struct pk_recognizer r = fresh(MAP_MODS, MAP_HOLDS);
	struct pk_gesture g[16];
	int n = run(&r, PB_UP, 0, 30, g, 16);       /* released inside chord window */
	n += run(&r, 0, 30, 100, g + n, 16 - n);
	CHECK(n == 1);
	CHECK(g[0].type == PK_G_DIR && g[0].dir == 8 && !g[0].repeat);
}

static void test_diagonal_chord(void)
{
	struct pk_recognizer r = fresh(MAP_MODS, MAP_HOLDS);
	struct pk_gesture g[16];
	int n = run(&r, PB_UP, 0, 40, g, 16);        /* first half of the chord */
	CHECK(n == 0);
	n += run(&r, PB_UP | PB_RIGHT, 40, 100, g + n, 16 - n);
	CHECK(n == 1 && g[0].dir == 9);
	/* releasing one half must not produce a cardinal step */
	n += run(&r, PB_RIGHT, 100, 200, g + n, 16 - n);
	n += run(&r, 0, 200, 250, g + n, 16 - n);
	CHECK(n == 1);
}

static void test_simultaneous_diagonal(void)
{
	struct pk_recognizer r = fresh(MAP_MODS, MAP_HOLDS);
	struct pk_gesture g[16];
	int n = run(&r, PB_DOWN | PB_LEFT, 0, 50, g, 16);
	CHECK(n == 1 && g[0].dir == 1);
}

static void test_slow_second_press_is_cardinal_then_diagonal(void)
{
	struct pk_recognizer r = fresh(MAP_MODS, MAP_HOLDS);
	struct pk_gesture g[16];
	int n = run(&r, PB_LEFT, 0, 150, g, 16);     /* past chord window */
	CHECK(n == 1 && g[0].dir == 4);
	n += run(&r, PB_LEFT | PB_UP, 150, 200, g + n, 16 - n);
	CHECK(n == 2 && g[1].dir == 7);
}

static void test_repeat(void)
{
	struct pk_recognizer r = fresh(MAP_MODS, MAP_HOLDS);
	struct pk_gesture g[32];
	int n = run(&r, PB_RIGHT, 0, 1000, g, 32);
	int i, repeats = 0;
	CHECK(n >= 3);
	CHECK(g[0].dir == 6 && !g[0].repeat);
	for (i = 1; i < n; i++) if (g[i].repeat && g[i].dir == 6) repeats++;
	CHECK(repeats == n - 1);
}

static void test_opposites_ignored(void)
{
	struct pk_recognizer r = fresh(MAP_MODS, MAP_HOLDS);
	struct pk_gesture g[16];
	int n = run(&r, PB_UP | PB_DOWN, 0, 200, g, 16);
	CHECK(n == 0);
}

static void test_long_modifier_press_is_peek(void)
{
	struct pk_recognizer r = fresh(MAP_MODS, MAP_HOLDS);
	struct pk_gesture g[16];
	int n = run(&r, PB_L, 0, 800, g, 16);
	n += run(&r, 0, 800, 850, g + n, 16 - n);
	CHECK(n == 0);
}

static void test_menu_buttons_are_immediate(void)
{
	/* Outside the map no button is deferred, so menus feel instant. */
	struct pk_recognizer r = fresh(0, 0);
	struct pk_gesture g[16];
	int n = run(&r, PB_B, 0, 10, g, 16);
	CHECK(n == 1 && g[0].type == PK_G_TAP && g[0].button == PB_B);
}

static void test_modifier_with_direction(void)
{
	/* Hold B, press a direction: the direction carries B, and B must not
	 * tap on release. */
	struct pk_recognizer r = fresh(MAP_MODS, MAP_HOLDS);
	struct pk_gesture g[16];
	int n = run(&r, PB_B, 0, 50, g, 16);
	CHECK(n == 0);
	n += run(&r, PB_B | PB_LEFT, 50, 150, g + n, 16 - n);
	CHECK(n == 1 && g[0].type == PK_G_DIR && g[0].dir == 4 && (g[0].mods & PB_B));
	n += run(&r, PB_B, 150, 200, g + n, 16 - n);
	n += run(&r, 0, 200, 250, g + n, 16 - n);
	CHECK(n == 1);
}

static void test_modifier_tap_on_release(void)
{
	struct pk_recognizer r = fresh(MAP_MODS, MAP_HOLDS);
	struct pk_gesture g[16];
	int n = run(&r, PB_B, 0, 100, g, 16);
	CHECK(n == 0);                               /* nothing yet: B is deferred */
	n += run(&r, 0, 100, 150, g + n, 16 - n);
	CHECK(n == 1 && g[0].type == PK_G_TAP && g[0].button == PB_B);
}

static void test_hold_and_tap(void)
{
	struct pk_recognizer r = fresh(MAP_MODS, MAP_HOLDS);
	struct pk_gesture g[16];
	int n = run(&r, PB_R, 0, PK_HOLD_MS + 50, g, 16);
	CHECK(n == 1 && g[0].type == PK_G_HOLD && g[0].button == PB_R);
	n += run(&r, 0, PK_HOLD_MS + 50, PK_HOLD_MS + 100, g + n, 16 - n);
	CHECK(n == 1);                                 /* no tap after a hold */

	r = fresh(MAP_MODS, MAP_HOLDS);
	n = run(&r, PB_R, 0, 100, g, 16);
	n += run(&r, 0, 100, 150, g + n, 16 - n);
	CHECK(n == 1 && g[0].type == PK_G_TAP && g[0].button == PB_R);
}

int main(void)
{
	test_cardinal_tap();
	test_diagonal_chord();
	test_simultaneous_diagonal();
	test_slow_second_press_is_cardinal_then_diagonal();
	test_repeat();
	test_opposites_ignored();
	test_long_modifier_press_is_peek();
	test_menu_buttons_are_immediate();
	test_modifier_with_direction();
	test_modifier_tap_on_release();
	test_hold_and_tap();
	printf("%d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
