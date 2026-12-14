/*
 * win-pocket.c - NetHack's window port for the Analogue Pocket.
 *
 * NetHack talks to its user interface through a table of window procs
 * (doc/window.txt). This port implements them on a 320x240 frame and the
 * Pocket's twelve buttons:
 *
 *   rows 0-20   the map (NetHack's 80x21), at one of three zoom levels
 *   rows 21-22  the status lines
 *   rows 23-28  the message log, newest at the bottom
 *   last 8 px   the hint bar: what each button does right now
 *
 * Menus, text windows and the on-screen keyboard are drawn over that.
 *
 * NetHack says what it is waiting for, so the buttons always mean what
 * fits: a command on the map, a direction, a map position, a menu choice,
 * an answer from a list, or text. That "context" comes from which proc is
 * waiting and from program_state.input_state (command, getpos, getdir).
 *
 * The grammar is the same everywhere: A does it, B backs out, the D-pad
 * moves, Start finishes or opens the full command list, Select types.
 */
#include "hack.h"
#include "func_tab.h"

#include "gesture.h"
#include "hal.h"
#include "pocket.h"
#include "win-pocket.h"

/* --- screen layout ------------------------------------------------------- */

#define MAP_ROW0    0
#define MAP_ROWS    ROWNO                /* 21 */
#define STATUS_ROW0 (MAP_ROW0 + MAP_ROWS) /* 21 */
#define STATUS_ROWS 2
#define LOG_ROW0    (STATUS_ROW0 + STATUS_ROWS) /* 23 */
#define LOG_ROWS    (TERM_ROWS - LOG_ROW0)     /* 6 */
#define HINT_Y      (TERM_ROWS * CELL_H)       /* 232 */

#define MAP_PX_H    (MAP_ROWS * CELL_H)  /* 168 */

/* Map zoom: cell size and font for each level (Select cycles). */
struct zoom {
	int w, h;
	const struct pocket_font *font;
};
static const struct zoom zooms[] = {
	{ 4, 8, &font_4x8 },    /* the whole 80x21 map */
	{ 8, 8, &font_6x8 },    /* 40x21 around the hero */
	{ 12, 16, &font_11x16 } /* 26x10 around the hero */
};
#define NZOOM ((int) (sizeof zooms / sizeof zooms[0]))
static int zoom_level = 1;

/* NetHack's 16 colours, plus a dim grey for old messages. */
static uint16_t palette[CLR_MAX];
static uint16_t c_bg, c_dim, c_text, c_hint_bg, c_hint_fg, c_sel_bg,
	c_cursor, c_prompt_bg;

static void init_palette(void)
{
	static const uint8_t rgb[CLR_MAX][3] = {
		{ 0x60, 0x60, 0x78 }, /* black: shown dark grey-blue */
		{ 0xd0, 0x30, 0x30 }, { 0x30, 0xb0, 0x30 }, { 0xb0, 0x80, 0x30 },
		{ 0x40, 0x50, 0xe0 }, { 0xb0, 0x40, 0xb0 }, { 0x30, 0xb0, 0xb0 },
		{ 0xb8, 0xb8, 0xb8 }, /* gray */
		{ 0xb8, 0xb8, 0xb8 }, /* NO_COLOR */
		{ 0xff, 0x90, 0x20 }, { 0x50, 0xff, 0x50 }, { 0xff, 0xff, 0x50 },
		{ 0x70, 0x90, 0xff }, { 0xff, 0x70, 0xff }, { 0x50, 0xff, 0xff },
		{ 0xff, 0xff, 0xff }
	};
	int i;

	for (i = 0; i < CLR_MAX; i++)
		palette[i] = rgb565(rgb[i][0], rgb[i][1], rgb[i][2]);
	c_bg = rgb565(0, 0, 0);
	c_dim = rgb565(0x80, 0x80, 0x80);
	c_text = rgb565(0xe0, 0xe0, 0xe0);
	c_hint_bg = rgb565(0x20, 0x28, 0x40);
	c_hint_fg = rgb565(0xd0, 0xd8, 0xff);
	c_sel_bg = rgb565(0x30, 0x40, 0x90);
	c_cursor = rgb565(0xff, 0xff, 0x60);
	c_prompt_bg = rgb565(0x40, 0x30, 0x10);
}

/* --- window state -------------------------------------------------------- */

struct pitem {
	anything id;
	char sel;          /* accelerator letter, 0 for headings */
	int attr, clr;
	char *text;
	boolean selectable, selected;
};

struct pwin {
	boolean used;
	int type;
	int cury;
	/* NHW_TEXT and NHW_MENU used as text: lines */
	char **lines;
	int nlines, lcap;
	/* NHW_MENU: items */
	struct pitem *items;
	int nitems, icap;
	char *prompt;
};

#define MAXWIN 20
static struct pwin wins[MAXWIN];

/* The map: what NetHack drew in each grid. */
struct cell {
	char ch;
	uint8_t color;
	uint16_t flags;    /* MG_* */
};
static struct cell map[ROWNO][COLNO];
static int map_curx, map_cury;   /* map cursor (getpos), from curs() */
static int view_x, view_y;       /* where the view is centred (cliparound) */

static char status_lines[STATUS_ROWS][COLNO + 1];
/* Colour of each status cell (an index into palette; NO_COLOR = text). */
static uint8_t status_clr[STATUS_ROWS][COLNO + 1];
/* Each field's colour from NetHack's hilite rules, and HP as a percent. */
static int status_fld_clr[MAXBLSTATS];
static int status_hp_pct = 100;

/* The message log: the last LOG_KEEP lines, `log_new` of them not yet
 * acknowledged by a key press. */
#define LOG_KEEP 64
static char log_lines[LOG_KEEP][COLNO + 1];
static int log_count, log_new;

static boolean frame_dirty = TRUE;

/* --- input contexts -------------------------------------------------------- */

enum ctx {
	CTX_OTHER = 0,   /* a raw key read anywhere else */
	CTX_COMMAND,     /* the map, waiting for a command */
	CTX_GETPOS,      /* choosing a map position */
	CTX_DIR,         /* "In what direction?" */
	CTX_CHOICE,      /* yn_function with a list of answers */
	CTX_CHAR,        /* yn_function taking any key (item letters...) */
	CTX_MORE,        /* --More-- */
	CTX_MENU,        /* a menu or text window */
	CTX_TEXT         /* typing a line (on-screen keyboard) */
};

static enum ctx cur_ctx;
static struct pk_recognizer rec;
static uint32_t last_input_ms;
static long checkpoint_moves = -1;

/* Keys waiting to be read by NetHack (one gesture can make several). */
static int keyq[16];
static int keyq_head, keyq_len;

static void queue_key(int k)
{
	if (keyq_len < (int) (sizeof keyq / sizeof keyq[0])) {
		keyq[(keyq_head + keyq_len) % 16] = k;
		keyq_len++;
	}
}

static void queue_keys(const char *s)
{
	while (*s)
		queue_key((unsigned char) *s++);
}

static int pop_key(void)
{
	int k = keyq[keyq_head];

	keyq_head = (keyq_head + 1) % 16;
	keyq_len--;
	return k;
}

/* --- drawing helpers --------------------------------------------------- */

static uint16_t *fb;

static void fill(int x, int y, int w, int h, uint16_t c)
{
	int i, j;

	if (x < 0) { w += x; x = 0; }
	if (y < 0) { h += y; y = 0; }
	if (x + w > POCKET_FB_W) w = POCKET_FB_W - x;
	if (y + h > POCKET_FB_H) h = POCKET_FB_H - y;
	for (j = 0; j < h; j++) {
		uint16_t *row = fb + (y + j) * POCKET_FB_W + x;
		for (i = 0; i < w; i++)
			row[i] = c;
	}
}

static void frame_rect(int x, int y, int w, int h, uint16_t c)
{
	fill(x, y, w, 1, c);
	fill(x, y + h - 1, w, 1, c);
	fill(x, y, 1, h, c);
	fill(x + w - 1, y, 1, h, c);
}

/* One glyph, centred in a w x h cell at (x, y); the cell is not cleared. */
static void glyph(int x, int y, int w, int h, const struct pocket_font *f,
                  unsigned char ch, uint16_t fg)
{
	const uint16_t *g = f->bits + ch * f->height;
	int ox = x + (w - f->width) / 2, oy = y + (h - f->height) / 2;
	int i, j;

	for (j = 0; j < f->height; j++) {
		int py = oy + j;

		if (py < 0 || py >= POCKET_FB_H || !g[j])
			continue;
		for (i = 0; i < f->width; i++) {
			int px = ox + i;

			if (px >= 0 && px < POCKET_FB_W && (g[j] & (0x8000u >> i)))
				fb[py * POCKET_FB_W + px] = fg;
		}
	}
}

/* Text in the small font from a cell position; returns the next column. */
static int text_at(int col, int row, const char *s, uint16_t fg)
{
	for (; *s && col < TERM_COLS; s++, col++)
		glyph(col * CELL_W, row * CELL_H, CELL_W, CELL_H, &font_4x8,
		      (unsigned char) *s, fg);
	return col;
}

/* Text in a given font at pixel coordinates. */
static int text_px(int x, int y, const char *s, uint16_t fg,
                   const struct pocket_font *f)
{
	for (; *s && x + f->width <= POCKET_FB_W; s++, x += f->width)
		glyph(x, y, f->width, f->height, f, (unsigned char) *s, fg);
	return x;
}

/* --- the message log ---------------------------------------------------- */

static void log_push(const char *line)
{
	if (log_count == LOG_KEEP) {
		memmove(log_lines[0], log_lines[1], sizeof log_lines[0] * (LOG_KEEP - 1));
		log_count--;
	}
	snprintf(log_lines[log_count++], COLNO + 1, "%s", line);
	log_new++;
	frame_dirty = TRUE;
}

static void more_prompt(void);

/* Add a message, wrapped at word boundaries to the screen width.
 * POCKET_LOG=1 also prints messages on stderr (scripted runs). */
static void log_message(const char *msg)
{
	static int echo = -1;
	char buf[BUFSZ];
	const char *p = msg;

	if (echo < 0)
		echo = getenv("POCKET_LOG") != NULL;
	if (echo)
		fprintf(stderr, "msg: %s\n", msg);

	while (*p) {
		size_t len = strlen(p), cut = len;

		if (len > TERM_COLS) {
			cut = TERM_COLS;
			while (cut > TERM_COLS / 2 && p[cut] != ' ')
				cut--;
			if (p[cut] != ' ')
				cut = TERM_COLS;
		}
		/* A screenful of unseen lines: let the player read them first. */
		if (log_new >= LOG_ROWS)
			more_prompt();
		memcpy(buf, p, cut);
		buf[cut] = '\0';
		log_push(buf);
		p += cut;
		while (*p == ' ')
			p++;
	}
}

/* --- rendering ---------------------------------------------------------- */

/* Leftmost/topmost map grid shown at a zoom, keeping the view centre in
 * the middle where the map allows. */
static void view_origin(const struct zoom *z, int *ox, int *oy, int *cols,
                        int *rows)
{
	*cols = POCKET_FB_W / z->w;
	*rows = MAP_PX_H / z->h;
	*ox = view_x - *cols / 2;
	*oy = view_y - *rows / 2;
	if (*ox > COLNO - *cols) *ox = COLNO - *cols;
	if (*oy > ROWNO - *rows) *oy = ROWNO - *rows;
	if (*ox < 0) *ox = 0;
	if (*oy < 0) *oy = 0;
}

static void draw_map(void)
{
	const struct zoom *z = &zooms[zoom_level];
	int ox, oy, cols, rows, x, y;

	view_origin(z, &ox, &oy, &cols, &rows);
	for (y = 0; y < rows && oy + y < ROWNO; y++) {
		for (x = 0; x < cols && ox + x < COLNO; x++) {
			const struct cell *c = &map[oy + y][ox + x];
			int px = x * z->w, py = MAP_ROW0 * CELL_H + y * z->h;
			uint16_t fg = palette[c->color % CLR_MAX];

			if (!c->ch || c->ch == ' ')
				continue;
			if (c->flags & MG_DETECT) {
				fill(px, py, z->w, z->h, fg);
				fg = c_bg;
			}
			glyph(px, py, z->w, z->h, z->font, (unsigned char) c->ch, fg);
			if (c->flags & MG_PET)
				frame_rect(px, py, z->w, z->h, palette[CLR_GREEN]);
		}
	}

	/* The cursor: the hero on the map, or the spot being chosen. */
	if (cur_ctx == CTX_COMMAND || cur_ctx == CTX_GETPOS || cur_ctx == CTX_DIR) {
		int cx = (cur_ctx == CTX_GETPOS ? map_curx : u.ux) - ox;
		int cy = (cur_ctx == CTX_GETPOS ? map_cury : u.uy) - oy;

		if (cx >= 0 && cx < cols && cy >= 0 && cy < rows)
			frame_rect(cx * z->w - (zoom_level == 0), cy * z->h,
			           z->w + (zoom_level == 0) * 2, z->h, c_cursor);
	}
}

static void draw_status_and_log(void)
{
	int i, first;

	for (i = 0; i < STATUS_ROWS; i++) {
		const char *s = status_lines[i];
		int col;

		for (col = 0; s[col] && col < TERM_COLS; col++) {
			char one[2] = { s[col], '\0' };
			int clr = status_clr[i][col];

			text_at(col, STATUS_ROW0 + i, one,
			        clr == NO_COLOR ? c_text : palette[clr]);
		}
	}
	fill(0, LOG_ROW0 * CELL_H, POCKET_FB_W, 1, c_hint_bg);

	first = log_count - LOG_ROWS;
	for (i = 0; i < LOG_ROWS; i++) {
		int n = first + i;

		if (n < 0)
			continue;
		text_at(0, LOG_ROW0 + i, log_lines[n],
		        n >= log_count - log_new ? c_text : c_dim);
	}
}

static const char *hint_text(void);

static void draw_hint(void)
{
	fill(0, HINT_Y, POCKET_FB_W, HINT_H, c_hint_bg);
	text_at(0, TERM_ROWS, hint_text(), c_hint_fg);
}

/* Overlays drawn last: set by the modal loops below. */
static void (*overlay)(void);

static void render(void)
{
	fb = hal_framebuffer();
	fill(0, 0, POCKET_FB_W, POCKET_FB_H, c_bg);
	draw_map();
	draw_status_and_log();
	if (overlay)
		overlay();
	draw_hint();
	hal_present();
	frame_dirty = FALSE;
}

/* --- hint bar ----------------------------------------------------------- */

static const char *smart_label(void);
static boolean menu_pick_any;
static int menu_how;

static const char *hint_text(void)
{
	static char buf[TERM_COLS + 1];
	uint32_t held = rec.prev;

	switch (cur_ctx) {
	case CTX_COMMAND:
		if (held & PB_L)
			return "L+  +:Fight A:Pick up B:Drop X:Travel Y:Equipment R:Repeat";
		if (held & PB_B)
			return "B+  +:Rush";
		Snprintf(buf, sizeof buf,
		         "A:%s B+:Rush X:Actions Y:Inv R:Fire L:Look St:Cmds Se:Zoom",
		         smart_label());
		return buf;
	case CTX_GETPOS:
		return "+:Move B+:Far A:Pick B:Cancel R/L:Monster X:Object Y:Self St:Stairs";
	case CTX_DIR:
		return "+:Direction A:Self X:Up Y:Down B:Cancel";
	case CTX_CHOICE:
		return "</>:Choose A:Answer B:Cancel Se:Type a key";
	case CTX_CHAR:
		return "A:List X:All items B:Cancel Se:Type a key";
	case CTX_MORE:
		return "A:Continue";
	case CTX_MENU:
		if (menu_how == PICK_NONE)
			return "+:Scroll </>:Page A:Next page B:Close";
		return menu_pick_any
			? "+:Move </>:Page A:Toggle St:Done X:All B:Cancel"
			: "+:Move </>:Page A:Choose B:Back";
	case CTX_TEXT:
		return "+:Move A:Type B:Delete X:Space L:Shift St:Done";
	default:
		return "A:Enter B:Escape +:Keys Se:Type a key";
	}
}

/* --- smart action --------------------------------------------------------- */

/* What A does on the map: the obvious thing to do where the hero stands. */
static const char *smart_keys(const char **label)
{
	stairway *st = stairway_at(u.ux, u.uy);

	if (st && !st->up) {
		*label = st->isladder ? "Climb down" : "Descend";
		return ">";
	}
	/* Not the way out of the dungeon (the up stairs on level 1): that
	 * ends the game, so it is only offered with the Amulet. Up there,
	 * '<' from the command list still asks, as NetHack always does. */
	if (st && st->up && (ledger_no(&u.uz) != 1 || u.uhave.amulet)) {
		*label = st->isladder ? "Climb up" : "Ascend";
		return "<";
	}
	if (OBJ_AT(u.ux, u.uy)) {
		*label = "Pick up";
		return ",";
	}
	*label = "Search";
	return "s";
}

static const char *smart_label(void)
{
	const char *label;

	(void) smart_keys(&label);
	return label;
}

/* --- the input loop ------------------------------------------------------- */

#define IDLE_CHECKPOINT_MS 5000

/* Direction 1-9 (keypad layout) to NetHack's movement key. */
static char dir_key(int dir)
{
	/* gc.Cmd.dirchars: W NW N NE E SE S SW, then up and down */
	static const int index[10] = { -1, 7, 6, 5, 0, -1, 4, 1, 2, 3 };

	if (dir < 1 || dir > 9 || index[dir] < 0)
		return '.';
	return gc.Cmd.dirchars[index[dir]];
}

static char rush_key(int dir)
{
	char k = dir_key(dir);

	/* Shift+direction rushes when the letters move (number_pad off). */
	return gc.Cmd.num_pad ? k : highc(k);
}

static void set_ctx(enum ctx c)
{
	uint32_t mods = 0, holds = 0;

	if (cur_ctx != c)
		frame_dirty = TRUE;
	cur_ctx = c;
	switch (c) {
	case CTX_COMMAND:
		mods = PB_L | PB_B;
		holds = PB_R | PB_SELECT;
		break;
	case CTX_GETPOS:
		mods = PB_B;
		break;
	default:
		break;
	}
	pk_rec_configure(&rec, mods, holds);
}

static void quick_actions(void);
static int ext_cmd_menu(void);
static void keyboard_char(void);

/* A gesture in a context becomes keys for NetHack (queue_key). */
static void handle_gesture(const struct pk_gesture *g)
{
	const char *label;

	switch (cur_ctx) {
	case CTX_COMMAND:
		if (g->type == PK_G_DIR) {
			if (g->mods & PB_L) {
				queue_key('F');
				queue_key(dir_key(g->dir));
			} else if (g->mods & PB_B) {
				queue_key(rush_key(g->dir));
			} else {
				queue_key(dir_key(g->dir));
			}
			return;
		}
		if (g->type == PK_G_HOLD) {
			if (g->button == PB_R)
				queue_key(';');          /* farlook */
			else if (g->button == PB_SELECT)
				queue_key(C('p'));       /* message history */
			return;
		}
		if (g->mods & PB_L) {
			switch (g->button) {
			case PB_A: queue_key(','); break;
			case PB_B: queue_key('d'); break;
			case PB_X: queue_key('_'); break;   /* travel */
			case PB_Y: queue_key('*'); break;
			case PB_R: queue_key(C('a')); break;
			}
			return;
		}
		switch (g->button) {
		case PB_A: queue_keys(smart_keys(&label)); break;
		case PB_X: quick_actions(); break;
		case PB_Y: queue_key('i'); break;
		case PB_R: queue_key('f'); break;
		case PB_L: queue_key(':'); break;
		case PB_START: queue_key('#'); break;
		case PB_SELECT:
			zoom_level = (zoom_level + 1) % NZOOM;
			frame_dirty = TRUE;
			break;
		}
		return;

	case CTX_GETPOS:
		if (g->type == PK_G_DIR) {
			queue_key((g->mods & PB_B) ? rush_key(g->dir) : dir_key(g->dir));
			return;
		}
		switch (g->button) {
		case PB_A: queue_key(gc.Cmd.spkeys[NHKF_GETPOS_PICK]); break;
		case PB_B: queue_key('\033'); break;
		case PB_R: queue_key(gc.Cmd.spkeys[NHKF_GETPOS_MON_NEXT]); break;
		case PB_L: queue_key(gc.Cmd.spkeys[NHKF_GETPOS_MON_PREV]); break;
		case PB_Y: queue_key(gc.Cmd.spkeys[NHKF_GETPOS_SELF]); break;
		case PB_X: queue_key(gc.Cmd.spkeys[NHKF_GETPOS_OBJ_NEXT]); break;
		/* A map symbol moves the cursor to the next one shown: here the
		 * down stairs, the usual place to travel to. */
		case PB_START: queue_key('>'); break;
		case PB_SELECT: keyboard_char(); break;
		}
		return;

	case CTX_DIR:
		if (g->type == PK_G_DIR) {
			queue_key(dir_key(g->dir));
			return;
		}
		switch (g->button) {
		case PB_A: queue_key(gc.Cmd.spkeys[NHKF_GETDIR_SELF]); break;
		case PB_X: queue_key('<'); break;
		case PB_Y: queue_key('>'); break;
		case PB_B: queue_key('\033'); break;
		case PB_SELECT: keyboard_char(); break;
		}
		return;

	case CTX_CHAR:
		switch (g->type == PK_G_TAP ? g->button : 0) {
		case PB_A: queue_key('?'); break;
		case PB_X: queue_key('*'); break;
		case PB_B: queue_key('\033'); break;
		case PB_SELECT: keyboard_char(); break;
		}
		return;

	default:
		/* CTX_OTHER: a raw key outside any prompt we know. */
		if (g->type == PK_G_DIR) {
			queue_key(dir_key(g->dir));
			return;
		}
		switch (g->button) {
		case PB_A: queue_key('\n'); break;
		case PB_B: queue_key('\033'); break;
		case PB_X: queue_key(' '); break;
		case PB_SELECT: keyboard_char(); break;
		}
		return;
	}
}

/* The simulator's window was closed: keep what can be kept, then go. */
static void quit_requested(void)
{
	if (cur_ctx == CTX_COMMAND && program_state.something_worth_saving) {
		save_currentstate();
	}
	pocket_persist();
	hal_shutdown();
	exit(EXIT_SUCCESS);
}

/* Poll buttons until a gesture is made; returns it. Used by the modal
 * loops (menus, keyboard, prompts) that act on gestures themselves. */
static struct pk_gesture wait_gesture(void)
{
	struct pk_gesture g[8];

	for (;;) {
		uint32_t now;
		int n;

		if (frame_dirty)
			render();
		if (hal_quit_requested())
			quit_requested();
		now = hal_ticks_ms();
		n = pk_rec_update(&rec, hal_buttons(), now, g, 8);
		if (rec.prev != 0 || n)
			last_input_ms = now;
		if ((rec.prev & (PB_L | PB_B)) && cur_ctx == CTX_COMMAND)
			frame_dirty = TRUE;   /* the hint bar shows the held layer */
		if (n) {
			frame_dirty = TRUE;
			return g[0];
		}
		hal_sleep_ms(8);
	}
}

/* Wait for a key for NetHack in context `c`. */
static int wait_key(enum ctx c)
{
	struct pk_gesture g[8];

	set_ctx(c);
	pocket_persist();
	last_input_ms = hal_ticks_ms();
	while (!keyq_len) {
		uint32_t now, held_before = rec.prev;
		int i, n;

		if (frame_dirty)
			render();
		if (hal_quit_requested())
			quit_requested();
		now = hal_ticks_ms();
		n = pk_rec_update(&rec, hal_buttons(), now, g, 8);
		if (rec.prev != held_before)
			frame_dirty = TRUE;
		if (rec.prev || n)
			last_input_ms = now;
		for (i = 0; i < n; i++)
			handle_gesture(&g[i]);

		/* Idle at the map: checkpoint, so switching the Pocket off
		 * loses nothing (NetHack recovers from it on the next start). */
		if (c == CTX_COMMAND && svm.moves != checkpoint_moves
		    && now - last_input_ms >= IDLE_CHECKPOINT_MS) {
			checkpoint_moves = svm.moves;
			save_currentstate();
			pocket_persist();
		}
		if (!keyq_len)
			hal_sleep_ms(8);
	}
	/* The player has seen the messages so far. */
	if (log_new) {
		log_new = 0;
		frame_dirty = TRUE;
	}
	return pop_key();
}

static void more_prompt(void)
{
	enum ctx saved = cur_ctx;
	struct pk_gesture g;

	set_ctx(CTX_MORE);
	frame_dirty = TRUE;
	for (;;) {
		g = wait_gesture();
		if (g.type == PK_G_TAP && (g.button & (PB_A | PB_B | PB_START)))
			break;
	}
	log_new = 0;
	set_ctx(saved);
}

/* --- menus and text windows ------------------------------------------------ */

static struct pwin *menu_win;
static int menu_top, menu_cursor;

/* Rows a menu window shows (lines or items), and the first of them. */
static int menu_body_row0(void)
{
	return (menu_win && menu_win->prompt) ? 1 : 0;
}

static int menu_page_rows(void)
{
	return TERM_ROWS - menu_body_row0();
}

static int menu_count(void)
{
	return menu_win->nitems ? menu_win->nitems : menu_win->nlines;
}

static void draw_menu_overlay(void)
{
	struct pwin *w = menu_win;
	int row0 = menu_body_row0(), rows = menu_page_rows(), i;

	fill(0, 0, POCKET_FB_W, HINT_Y, c_bg);
	if (w->prompt) {
		fill(0, 0, POCKET_FB_W, CELL_H, c_prompt_bg);
		text_at(0, 0, w->prompt, c_text);
	}
	for (i = 0; i < rows && menu_top + i < menu_count(); i++) {
		int n = menu_top + i, row = row0 + i;

		if (w->nitems) {
			struct pitem *it = &w->items[n];
			char buf[BUFSZ];
			uint16_t fg = it->clr != NO_COLOR && it->clr >= 0
				? palette[it->clr % CLR_MAX] : c_text;

			if (n == menu_cursor && it->selectable)
				fill(0, row * CELL_H, POCKET_FB_W, CELL_H, c_sel_bg);
			if (it->selectable)
				Snprintf(buf, sizeof buf, "%c %c %s", it->sel ? it->sel : ' ',
				         it->selected ? '+' : '-', it->text);
			else
				Snprintf(buf, sizeof buf, "%s", it->text);
			/* Headings are the unselectable lines in bold or inverse. */
			text_at(0, row, buf,
			        it->selectable || it->attr == ATR_NONE
			            ? fg : palette[CLR_YELLOW]);
		} else {
			text_at(0, row, w->lines[n], c_text);
		}
	}
	if (menu_count() > rows) {
		char pos[24];

		Snprintf(pos, sizeof pos, "(%d of %d)", menu_top / rows + 1,
		         (menu_count() + rows - 1) / rows);
		text_at(TERM_COLS - (int) strlen(pos), TERM_ROWS - 1, pos,
		        palette[CLR_CYAN]);
	}
}

/* Move the cursor to the next selectable item in `step` direction. */
static void menu_move(int step)
{
	int n = menu_cursor;

	if (!menu_win->nitems) {
		/* Text: scroll. */
		menu_top += step * 1;
		goto clamp;
	}
	for (;;) {
		n += step;
		if (n < 0 || n >= menu_win->nitems)
			return;
		if (menu_win->items[n].selectable)
			break;
	}
	menu_cursor = n;
	if (menu_cursor < menu_top)
		menu_top = menu_cursor;
	if (menu_cursor >= menu_top + menu_page_rows())
		menu_top = menu_cursor - menu_page_rows() + 1;
 clamp:
	if (menu_top > menu_count() - menu_page_rows())
		menu_top = menu_count() - menu_page_rows();
	if (menu_top < 0)
		menu_top = 0;
	frame_dirty = TRUE;
}

static void menu_page(int step)
{
	int rows = menu_page_rows(), i;

	menu_top += step * rows;
	if (menu_top > menu_count() - rows)
		menu_top = menu_count() - rows;
	if (menu_top < 0)
		menu_top = 0;
	if (menu_win->nitems) {
		/* First selectable item on the new page. */
		for (i = menu_top; i < menu_win->nitems && i < menu_top + rows; i++)
			if (menu_win->items[i].selectable) {
				menu_cursor = i;
				break;
			}
	}
	frame_dirty = TRUE;
}

/* Show a menu or text window until the player is done with it. Returns
 * FALSE if it was cancelled (B). */
static boolean run_menu(struct pwin *w, int how)
{
	struct pwin *saved_win = menu_win;
	void (*saved_overlay)(void) = overlay;
	enum ctx saved_ctx = cur_ctx;
	boolean ok = FALSE, done = FALSE;
	int i;

	menu_win = w;
	menu_how = how;
	menu_pick_any = (how == PICK_ANY);
	menu_top = 0;
	menu_cursor = 0;
	if (w->nitems) {
		for (i = 0; i < w->nitems && !w->items[i].selectable; i++)
			;
		menu_cursor = i < w->nitems ? i : 0;
		if (menu_cursor >= menu_page_rows())
			menu_top = menu_cursor;
	}
	overlay = draw_menu_overlay;
	set_ctx(CTX_MENU);
	frame_dirty = TRUE;

	while (!done) {
		struct pk_gesture g = wait_gesture();
		struct pitem *it = w->nitems ? &w->items[menu_cursor] : NULL;

		if (g.type == PK_G_DIR) {
			if (g.dir == 8) menu_move(-1);
			else if (g.dir == 2) menu_move(1);
			else if (g.dir == 4) menu_page(-1);
			else if (g.dir == 6) menu_page(1);
			continue;
		}
		if (g.type != PK_G_TAP)
			continue;
		switch (g.button) {
		case PB_A:
			if (how == PICK_ANY && it && it->selectable) {
				it->selected = !it->selected;
				frame_dirty = TRUE;
			} else if (how == PICK_ONE && it && it->selectable) {
				for (i = 0; i < w->nitems; i++)
					w->items[i].selected = FALSE;
				it->selected = TRUE;
				ok = done = TRUE;
			} else if (how == PICK_NONE) {
				/* Text: page on, close at the end. */
				if (menu_top + menu_page_rows() < menu_count())
					menu_page(1);
				else
					ok = done = TRUE;
			}
			break;
		case PB_START:
			ok = done = TRUE;
			break;
		case PB_X:
			if (how == PICK_ANY) {
				boolean any_off = FALSE;

				for (i = 0; i < w->nitems; i++)
					if (w->items[i].selectable && !w->items[i].selected)
						any_off = TRUE;
				for (i = 0; i < w->nitems; i++)
					if (w->items[i].selectable)
						w->items[i].selected = any_off;
				frame_dirty = TRUE;
			}
			break;
		case PB_B:
			ok = (how == PICK_NONE);
			done = TRUE;
			break;
		case PB_L:
			menu_page(-1);
			break;
		case PB_R:
			menu_page(1);
			break;
		}
	}

	overlay = saved_overlay;
	menu_win = saved_win;
	menu_pick_any = FALSE;
	set_ctx(saved_ctx);
	frame_dirty = TRUE;
	return ok;
}

/* --- quick actions and the command list ------------------------------------ */

/* X on the map: the common actions, one press each. (The adaptive wheel
 * PocketAngband has is the next step; this is its plain first version.) */
static void quick_actions(void)
{
	static const struct {
		const char *label, *keys;
	} acts[] = {
		{ "Eat", "e" }, { "Quaff a potion", "q" }, { "Read", "r" },
		{ "Zap a wand", "z" }, { "Cast a spell", "Z" }, { "Apply a tool", "a" },
		{ "Wear armor", "W" }, { "Take off armor", "T" }, { "Wield a weapon", "w" },
		{ "Put on an accessory", "P" }, { "Remove an accessory", "R" },
		{ "Throw", "t" }, { "Open a door", "o" }, { "Close a door", "c" },
		{ "Kick", "\004" }, { "Pray", "#pray\n" }, { "Rest (search 20 turns)", "20s" },
		{ "Look here", ":" }, { "Drop", "d" }, { "Drop several", "D" },
		{ "Swap weapons", "x" }, { "Engrave", "E" }, { "Show discoveries", "\\" },
		{ "Character overview", "\030" }, { "Save and quit", "S" },
	};
	winid w = create_nhwindow(NHW_MENU);
	struct pwin *pw = &wins[w];
	int i, pick = -1;

	start_menu(w, MENU_BEHAVE_STANDARD);
	for (i = 0; i < (int) (sizeof acts / sizeof acts[0]); i++) {
		anything any;

		any = cg.zeroany;
		any.a_int = i + 1;
		add_menu(w, &nul_glyphinfo, &any, 0, 0, ATR_NONE, NO_COLOR,
		         acts[i].label, MENU_ITEMFLAGS_NONE);
	}
	end_menu(w, "Do what?");
	if (run_menu(pw, PICK_ONE))
		for (i = 0; i < pw->nitems; i++)
			if (pw->items[i].selected)
				pick = pw->items[i].id.a_int - 1;
	destroy_nhwindow(w);
	if (pick >= 0)
		queue_keys(acts[pick].keys);
}

/* Start on the map, '#': every extended command, in one list. */
static int ext_cmd_menu(void)
{
	winid w = create_nhwindow(NHW_MENU);
	struct pwin *pw = &wins[w];
	struct ext_func_tab *ef;
	int i, pick = -1;

	start_menu(w, MENU_BEHAVE_STANDARD);
	for (i = 0; (ef = extcmds_getentry(i)) != 0 && ef->ef_txt; i++) {
		anything any;
		char buf[BUFSZ];

		if ((ef->flags & (CMD_NOT_AVAILABLE | INTERNALCMD))
		    || !(ef->flags & AUTOCOMPLETE)
		    || (!wizard && (ef->flags & WIZMODECMD)))
			continue;
		any = cg.zeroany;
		any.a_int = i + 1;
		Snprintf(buf, sizeof buf, "%-14s %s", ef->ef_txt, ef->ef_desc);
		add_menu(w, &nul_glyphinfo, &any, 0, 0, ATR_NONE, NO_COLOR, buf,
		         MENU_ITEMFLAGS_NONE);
	}
	end_menu(w, "Which command?");
	if (run_menu(pw, PICK_ONE))
		for (i = 0; i < pw->nitems; i++)
			if (pw->items[i].selected)
				pick = pw->items[i].id.a_int - 1;
	destroy_nhwindow(w);
	return pick;
}

/* --- on-screen keyboard --------------------------------------------------- */

static const char *const kb_rows[2][5] = {
	{ "abcdefghijklm", "nopqrstuvwxyz", "0123456789-'.", ",:;!?#*@$/()&",
	  "+=_\"<>[]{}|~^" },
	{ "ABCDEFGHIJKLM", "NOPQRSTUVWXYZ", "0123456789-'.", ",:;!?#*@$/()&",
	  "+=_\"<>[]{}|~^" }
};
#define KB_COLS 13
#define KB_ROWS 5
static int kb_x, kb_y, kb_shift;
static const char *kb_prompt;
static char *kb_buf;

static void draw_keyboard(void)
{
	const struct pocket_font *f = &font_11x16;
	int kw = 16, kh = 18;
	int x0 = (POCKET_FB_W - KB_COLS * kw) / 2, y0 = 4 * CELL_H;
	int r, c;

	fill(x0 - 6, y0 - 6, KB_COLS * kw + 12, KB_ROWS * kh + 12, c_hint_bg);
	for (r = 0; r < KB_ROWS; r++)
		for (c = 0; c < KB_COLS; c++) {
			int x = x0 + c * kw, y = y0 + r * kh;

			if (r == kb_y && c == kb_x)
				fill(x, y, kw, kh, c_sel_bg);
			glyph(x, y, kw, kh, f, (unsigned char) kb_rows[kb_shift][r][c],
			      c_text);
		}

	/* The prompt and what has been typed, over the message log. */
	fill(0, LOG_ROW0 * CELL_H, POCKET_FB_W, LOG_ROWS * CELL_H, c_prompt_bg);
	if (kb_prompt)
		text_at(0, LOG_ROW0, kb_prompt, c_text);
	if (kb_buf) {
		int x = text_px(4, (LOG_ROW0 + 2) * CELL_H, kb_buf, c_cursor, &font_6x8);

		fill(x, (LOG_ROW0 + 3) * CELL_H - 1, 6, 1, c_cursor);
	}
}

/*
 * Type up to `max` characters into `buf` (already holding a default).
 * `one` makes the first typed key finish. Returns FALSE if cancelled.
 */
static boolean keyboard(const char *prompt, char *buf, size_t max, boolean one)
{
	void (*saved_overlay)(void) = overlay;
	enum ctx saved_ctx = cur_ctx;
	boolean ok = FALSE, done = FALSE;

	kb_prompt = prompt;
	kb_buf = buf;
	overlay = draw_keyboard;
	set_ctx(CTX_TEXT);
	frame_dirty = TRUE;
	while (!done) {
		struct pk_gesture g = wait_gesture();
		size_t len = strlen(buf);

		if (g.type == PK_G_DIR) {
			int dx = (g.dir % 3 == 0) - (g.dir % 3 == 1);
			int dy = (g.dir <= 3) - (g.dir >= 7);

			kb_x = (kb_x + dx + KB_COLS) % KB_COLS;
			kb_y = (kb_y + dy + KB_ROWS) % KB_ROWS;
			frame_dirty = TRUE;
			continue;
		}
		if (g.type != PK_G_TAP)
			continue;
		switch (g.button) {
		case PB_A:
		case PB_X:
			if (len + 1 < max) {
				buf[len] = g.button == PB_X ? ' ' : kb_rows[kb_shift][kb_y][kb_x];
				buf[len + 1] = '\0';
			}
			if (one)
				ok = done = TRUE;
			break;
		case PB_B:
			if (len)
				buf[len - 1] = '\0';
			else
				done = TRUE;
			break;
		case PB_L:
		case PB_R:
			kb_shift = !kb_shift;
			break;
		case PB_START:
			ok = done = TRUE;
			break;
		}
		frame_dirty = TRUE;
	}
	overlay = saved_overlay;
	kb_prompt = NULL;
	kb_buf = NULL;
	set_ctx(saved_ctx);
	frame_dirty = TRUE;
	return ok;
}

/* Select in a prompt: type any one key with the keyboard. */
static void keyboard_char(void)
{
	char buf[2] = "";

	if (keyboard("Type a key:", buf, sizeof buf, TRUE) && buf[0])
		queue_key((unsigned char) buf[0]);
}

/* --- window procs: set-up and windows ---------------------------------- */

static void free_lines(struct pwin *w);

char win_pocket_default_name[PL_NSIZ];

void win_pocket_game_over(void)
{
	log_message("The game is over. Press A to start a new one.");
	more_prompt();
}

static void pocket_init_nhwindows(int *argcp, char **argv)
{
	int i;

	/* Called again for each new game after one ends (pocket_exit): start
	 * from a clean screen, without the old game's windows. */
	for (i = 0; i < MAXWIN; i++)
		if (wins[i].used) {
			free_lines(&wins[i]);
			wins[i].used = FALSE;
		}
	memset(map, 0, sizeof map);
	memset(status_lines, 0, sizeof status_lines);
	memset(status_clr, NO_COLOR, sizeof status_clr);
	for (i = 0; i < MAXBLSTATS; i++)
		status_fld_clr[i] = NO_COLOR;
	status_hp_pct = 100;
	log_count = log_new = 0;
	keyq_len = 0;
	checkpoint_moves = -1;
	overlay = NULL;
	menu_win = NULL;
	frame_dirty = TRUE;

	init_palette();
	pk_rec_init(&rec);
	set_ctx(CTX_OTHER);
	iflags.window_inited = TRUE;
	/* The map fits the screen; no need to wrap the status lines. */
	iflags.wc2_statuslines = 2;
	render();
}

static void pocket_askname(void)
{
	char buf[PL_NSIZ];

	Strcpy(buf, win_pocket_default_name);
	if (!keyboard("Who are you? (Start when done)", buf, sizeof buf, FALSE)
	    || !*buf)
		Strcpy(buf, "Adventurer");
	(void) strncpy(svp.plname, buf, sizeof svp.plname - 1);
}

static void pocket_get_nh_event(void)
{
}

static void pocket_exit_nhwindows(const char *str)
{
	if (str && *str)
		log_message(str);
	render();
}

static void pocket_suspend_nhwindows(const char *str)
{
}

static void pocket_resume_nhwindows(void)
{
	frame_dirty = TRUE;
}

static void free_lines(struct pwin *w)
{
	int i;

	for (i = 0; i < w->nlines; i++)
		free(w->lines[i]);
	free(w->lines);
	w->lines = NULL;
	w->nlines = w->lcap = 0;
	for (i = 0; i < w->nitems; i++)
		free(w->items[i].text);
	free(w->items);
	w->items = NULL;
	w->nitems = w->icap = 0;
	free(w->prompt);
	w->prompt = NULL;
}

static winid pocket_create_nhwindow(int type)
{
	int i;

	for (i = 0; i < MAXWIN; i++)
		if (!wins[i].used)
			break;
	if (i == MAXWIN)
		panic("pocket: too many windows");
	memset(&wins[i], 0, sizeof wins[i]);
	wins[i].used = TRUE;
	wins[i].type = type;
	return i;
}

static void pocket_clear_nhwindow(winid window)
{
	struct pwin *w;

	if (window < 0 || window >= MAXWIN || !wins[window].used)
		return;
	w = &wins[window];
	switch (w->type) {
	case NHW_MESSAGE:
		log_new = 0;
		break;
	case NHW_MAP:
		memset(map, 0, sizeof map);
		break;
	case NHW_STATUS:
		memset(status_lines, 0, sizeof status_lines);
		break;
	default:
		free_lines(w);
		break;
	}
	frame_dirty = TRUE;
}

static void pocket_display_nhwindow(winid window, boolean blocking)
{
	struct pwin *w;

	if (window < 0 || window >= MAXWIN || !wins[window].used)
		return;
	w = &wins[window];
	switch (w->type) {
	case NHW_MESSAGE:
		if (blocking && log_new)
			more_prompt();
		break;
	case NHW_MAP:
	case NHW_STATUS:
		render();
		break;
	default:
		if (w->nlines || w->nitems)
			(void) run_menu(w, PICK_NONE);
		break;
	}
}

static void pocket_destroy_nhwindow(winid window)
{
	if (window < 0 || window >= MAXWIN || !wins[window].used)
		return;
	free_lines(&wins[window]);
	wins[window].used = FALSE;
	frame_dirty = TRUE;
}

static void pocket_curs(winid window, int x, int y)
{
	if (window < 0 || window >= MAXWIN || !wins[window].used)
		return;
	wins[window].cury = y;
	if (wins[window].type == NHW_MAP) {
		map_curx = x;
		map_cury = y;
		frame_dirty = TRUE;
	}
}

static void add_line(struct pwin *w, const char *str)
{
	if (w->nlines == w->lcap) {
		w->lcap = w->lcap ? w->lcap * 2 : 32;
		w->lines = realloc(w->lines, w->lcap * sizeof *w->lines);
		if (!w->lines)
			panic("pocket: out of memory");
	}
	w->lines[w->nlines++] = dupstr(str);
}

static void pocket_putstr(winid window, int attr, const char *str)
{
	struct pwin *w;

	if (window < 0 || window >= MAXWIN || !wins[window].used)
		return;
	w = &wins[window];
	switch (w->type) {
	case NHW_MESSAGE:
		log_message(str);
		break;
	case NHW_STATUS:
		if (w->cury >= 0 && w->cury < STATUS_ROWS)
			Snprintf(status_lines[w->cury], COLNO + 1, "%s", str);
		frame_dirty = TRUE;
		break;
	case NHW_MAP:
		break;
	default:
		add_line(w, str);
		break;
	}
}

static void pocket_display_file(const char *fname, boolean complain)
{
	genl_display_file(fname, complain);
}

static void pocket_start_menu(winid window, unsigned long mbehavior)
{
	if (window < 0 || window >= MAXWIN || !wins[window].used)
		return;
	free_lines(&wins[window]);
}

static void pocket_add_menu(winid window, const glyph_info *glyphinfo,
                            const ANY_P *identifier, char ch, char gch,
                            int attr, int clr, const char *str,
                            unsigned int itemflags)
{
	struct pwin *w;
	struct pitem *it;

	if (window < 0 || window >= MAXWIN || !wins[window].used)
		return;
	w = &wins[window];
	if (w->nitems == w->icap) {
		w->icap = w->icap ? w->icap * 2 : 32;
		w->items = realloc(w->items, w->icap * sizeof *w->items);
		if (!w->items)
			panic("pocket: out of memory");
	}
	it = &w->items[w->nitems++];
	memset(it, 0, sizeof *it);
	it->id = *identifier;
	it->sel = ch;
	it->attr = attr;
	it->clr = clr;
	it->text = dupstr(str);
	it->selectable = identifier->a_void != 0;
	it->selected = (itemflags & MENU_ITEMFLAGS_SELECTED) != 0;
}

static void pocket_end_menu(winid window, const char *prompt)
{
	struct pwin *w;
	char next = 'a';
	int i;

	if (window < 0 || window >= MAXWIN || !wins[window].used)
		return;
	w = &wins[window];
	if (prompt && *prompt)
		w->prompt = dupstr(prompt);
	/* Letters for items that have none, as the tty port does. */
	for (i = 0; i < w->nitems; i++) {
		if (!w->items[i].selectable || w->items[i].sel)
			continue;
		w->items[i].sel = next;
		next = next == 'z' ? 'A' : next == 'Z' ? 0 : next ? next + 1 : 0;
	}
}

static int pocket_select_menu(winid window, int how, MENU_ITEM_P **menu_list)
{
	struct pwin *w;
	int i, n = 0;

	*menu_list = NULL;
	if (window < 0 || window >= MAXWIN || !wins[window].used)
		return -1;
	w = &wins[window];
	if (!run_menu(w, how))
		return how == PICK_NONE ? 0 : -1;
	if (how == PICK_NONE)
		return 0;
	for (i = 0; i < w->nitems; i++)
		if (w->items[i].selected)
			n++;
	if (n) {
		MENU_ITEM_P *list = (MENU_ITEM_P *) alloc(n * sizeof *list);

		n = 0;
		for (i = 0; i < w->nitems; i++)
			if (w->items[i].selected) {
				list[n].item = w->items[i].id;
				list[n].count = -1L;
				list[n].itemflags = MENU_ITEMFLAGS_NONE;
				n++;
			}
		*menu_list = list;
	}
	return n;
}

static void pocket_mark_synch(void)
{
	render();
}

static void pocket_wait_synch(void)
{
	if (log_new)
		more_prompt();
	render();
}

static void pocket_cliparound(int x, int y)
{
	view_x = x;
	view_y = y;
	frame_dirty = TRUE;
}

static void pocket_print_glyph(winid window, coordxy x, coordxy y,
                               const glyph_info *glyphinfo,
                               const glyph_info *bkglyphinfo)
{
	struct cell *c;

	if (x < 0 || x >= COLNO || y < 0 || y >= ROWNO)
		return;
	c = &map[y][x];
	c->ch = (char) glyphinfo->ttychar;
	c->color = (uint8_t) glyphinfo->gm.sym.color;
	c->flags = (uint16_t) glyphinfo->gm.glyphflags;
	frame_dirty = TRUE;
}

static void pocket_raw_print(const char *str)
{
	fprintf(stderr, "%s\n", str);
	if (iflags.window_inited) {
		log_message(str);
		render();
	}
}

static void pocket_raw_print_bold(const char *str)
{
	pocket_raw_print(str);
}

/* --- window procs: input ------------------------------------------------- */

static enum ctx ctx_from_state(void)
{
	switch (program_state.input_state) {
	case commandInp: return CTX_COMMAND;
	case getposInp: return CTX_GETPOS;
	case getdirInp: return CTX_DIR;
	default: return CTX_OTHER;
	}
}

static int pocket_nhgetch(void)
{
	return wait_key(ctx_from_state());
}

static int pocket_nh_poskey(coordxy *x, coordxy *y, int *mod)
{
	return wait_key(ctx_from_state());
}

static void pocket_nhbell(void)
{
}

static int pocket_doprev_message(void)
{
	winid w = create_nhwindow(NHW_TEXT);
	int i;

	for (i = 0; i < log_count; i++)
		putstr(w, 0, log_lines[i]);
	display_nhwindow(w, TRUE);
	destroy_nhwindow(w);
	return 0;
}

/* The answers of a yn_function prompt, shown under the message log. */
static const char *yn_choices;
static int yn_sel;

static void draw_yn(void)
{
	int i, n = 0, col, row = TERM_ROWS - 1;
	const char *q = log_count ? log_lines[log_count - 1] : "";

	for (i = 0; yn_choices[i] && yn_choices[i] != '\033'; i++)
		n++;
	/* The question (the newest log line), then the answers after it. */
	col = (int) strlen(q) + 1;
	if (col + 3 * n > TERM_COLS)
		col = TERM_COLS - 3 * n;
	fill(0, row * CELL_H, POCKET_FB_W, CELL_H, c_prompt_bg);
	text_at(0, row, q, c_text);
	fill(col * CELL_W - 2, row * CELL_H, (3 * n) * CELL_W + 2, CELL_H,
	     c_prompt_bg);
	for (i = 0; i < n; i++) {
		char str[2] = { yn_choices[i], '\0' };

		if (i == yn_sel)
			fill(col * CELL_W - 2, row * CELL_H, CELL_W + 4, CELL_H, c_sel_bg);
		text_at(col, row, str, i == yn_sel ? c_cursor : c_text);
		col += 3;
	}
}

/*
 * Some prompts give their answers only in the text ("Shall I pick a
 * character for you? [ynaq]"). Returns those answers, or NULL when the
 * prompt asks for an item ("[a-e or ?*]"): there, A opens the item list.
 */
static const char *choices_from_prompt(const char *query)
{
	static char buf[64];
	const char *open = strrchr(query, '['), *p;
	size_t n = 0;

	if (!open || !strchr(open, ']') || strstr(open, " or ")
	    || strchr(open, '?'))
		return NULL;
	for (p = open + 1; *p && *p != ']' && n + 1 < sizeof buf; p++) {
		if (p[1] == '-' && p[2] && p[2] != ']') {
			char c;

			for (c = p[0]; c <= p[2] && n + 1 < sizeof buf; c++)
				buf[n++] = c;
			p += 2;
		} else if (*p != ' ') {
			buf[n++] = *p;
		}
	}
	buf[n] = '\0';
	return n ? buf : NULL;
}

static char pocket_yn_function(const char *query, const char *resp, char def)
{
	char prompt[BUFSZ], ans = '\033';
	int nvisible;

	/* The question goes to the log, like any message. */
	if (resp && *resp && !strchr(query, '['))
		Snprintf(prompt, sizeof prompt, "%s [%s] ", query, resp);
	else
		Snprintf(prompt, sizeof prompt, "%s ", query);
	if (log_new >= LOG_ROWS - 1)
		more_prompt();
	log_message(prompt);

	if ((!resp || !*resp) && program_state.input_state != getdirInp)
		resp = choices_from_prompt(query);
	if (!resp || !*resp) {
		/* Any key: a direction, or an item letter and the like. */
		int k = wait_key(program_state.input_state == getdirInp
		                 ? CTX_DIR : CTX_CHAR);

		return (char) k;
	}

	nvisible = (int) (strchr(resp, '\033') ? strchr(resp, '\033') - resp
	                                       : (long) strlen(resp));
	yn_choices = resp;
	yn_sel = def && strchr(resp, def) ? (int) (strchr(resp, def) - resp) : 0;
	if (yn_sel >= nvisible)
		yn_sel = 0;
	overlay = draw_yn;
	set_ctx(CTX_CHOICE);
	frame_dirty = TRUE;
	for (;;) {
		struct pk_gesture g = wait_gesture();

		if (g.type == PK_G_DIR) {
			if (g.dir == 4 || g.dir == 8)
				yn_sel = (yn_sel + nvisible - 1) % nvisible;
			else if (g.dir == 6 || g.dir == 2)
				yn_sel = (yn_sel + 1) % nvisible;
			frame_dirty = TRUE;
			continue;
		}
		if (g.type != PK_G_TAP)
			continue;
		if (g.button == PB_A) {
			ans = resp[yn_sel];
			break;
		}
		if (g.button == PB_B) {
			ans = strchr(resp, 'q') ? 'q' : strchr(resp, 'n') ? 'n' : def;
			break;
		}
		if (g.button == PB_SELECT) {
			char buf[2] = "";

			if (keyboard(query, buf, sizeof buf, TRUE) && buf[0]
			    && strchr(resp, buf[0])) {
				ans = buf[0];
				break;
			}
			overlay = draw_yn;
		}
	}
	overlay = NULL;
	log_new = 0;
	frame_dirty = TRUE;
	return ans;
}

static void pocket_getlin(const char *ques, char *input)
{
	char buf[BUFSZ] = "";

	if (keyboard(ques, buf, COLNO, FALSE))
		Strcpy(input, buf);
	else
		Strcpy(input, "\033");
}

static int pocket_get_ext_cmd(void)
{
	return ext_cmd_menu();
}

static void pocket_number_pad(int state)
{
}

static void pocket_delay_output(void)
{
	render();
	hal_sleep_ms(30);
}

static void pocket_outrip(winid tmpwin, int how, time_t when)
{
	genl_outrip(tmpwin, how, when);
}

static void pocket_update_inventory(int arg)
{
}

static win_request_info *pocket_ctrl_nhwindow(winid window, int request,
                                              win_request_info *wri)
{
	return (win_request_info *) 0;
}

/*
 * The status lines: NetHack's generic code lays them out (genl_status_
 * update, into the status window's two lines); we then colour the fields
 * that warn of danger. A colour from the player's own hilite_status rules
 * comes first; otherwise HP goes yellow, orange then red as it falls, and
 * hunger, encumbrance and conditions take colours by how bad they are.
 */
extern char *status_vals[MAXBLSTATS];

struct status_word {
	const char *word;
	int clr;
};

static const struct status_word status_words[] = {
	/* hunger */
	{ "Hungry", CLR_YELLOW }, { "Weak", CLR_ORANGE },
	{ "Fainting", CLR_RED }, { "Fainted", CLR_RED },
	/* encumbrance */
	{ "Burdened", CLR_YELLOW }, { "Stressed", CLR_ORANGE },
	{ "Strained", CLR_RED }, { "Overtaxed", CLR_RED },
	{ "Overloaded", CLR_RED },
	/* conditions: deadly, troublesome, then neutral */
	{ "Stone", CLR_RED }, { "Slime", CLR_RED }, { "Strngl", CLR_RED },
	{ "FoodPois", CLR_RED }, { "TermIll", CLR_RED },
	{ "Stun", CLR_YELLOW }, { "Conf", CLR_YELLOW },
	{ "Hallu", CLR_BRIGHT_MAGENTA }, { "Blind", CLR_YELLOW },
	{ "Deaf", CLR_YELLOW },
	{ "Lev", CLR_BRIGHT_CYAN }, { "Fly", CLR_BRIGHT_CYAN },
	{ "Ride", CLR_BRIGHT_CYAN },
};

/* Colour the first whole-word 'word' on status line 'row'. */
static void status_colour_word(int row, const char *word, int clr)
{
	const char *line = status_lines[row], *p = line;
	size_t n = strlen(word);

	while ((p = strstr(p, word)) != 0) {
		if ((p == line || p[-1] == ' ')
		    && (p[n] == '\0' || p[n] == ' ')) {
			memset(&status_clr[row][p - line], clr, n);
			return;
		}
		p += n;
	}
}

/* Colour the HP field ("HP:12(20)") on line 'row', if it is there. */
static void status_colour_hp(int row)
{
	const char *line = status_lines[row], *p = strstr(line, "HP:"), *e;
	int clr = status_fld_clr[BL_HP];

	if (!p)
		return;
	if (clr == NO_COLOR) {
		/* NetHack's 'percent' is only filled in for hilite rules */
		int hp = Upolyd ? u.mh : u.uhp, hpmax = Upolyd ? u.mhmax : u.uhpmax;

		status_hp_pct = hpmax > 0 ? hp * 100 / hpmax : 100;
		if (status_hp_pct < 15 || hp < 6)
			clr = CLR_RED;
		else if (status_hp_pct < 34)
			clr = CLR_ORANGE;
		else if (status_hp_pct < 67)
			clr = CLR_YELLOW;
		else
			return;
	}
	e = strchr(p, ')');
	e = e ? e + 1 : p + strcspn(p, " ");
	memset(&status_clr[row][p - line], clr, e - p);
}

static void status_colour(void)
{
	int row;
	size_t i;

	memset(status_clr, NO_COLOR, sizeof status_clr);
	for (row = 0; row < STATUS_ROWS; row++) {
		status_colour_hp(row);
		if (row == 0)
			continue;   /* line 1 is name, characteristics, alignment */
		for (i = 0; i < SIZE(status_words); i++) {
			int clr = status_words[i].clr;

			/* hunger and encumbrance: the player's rule, if any */
			if (i < 9) {
				int fld = i < 4 ? BL_HUNGER : BL_CAP;

				if (status_fld_clr[fld] != NO_COLOR)
					clr = status_fld_clr[fld];
			}
			status_colour_word(row, status_words[i].word, clr);
		}
	}
}

static void pocket_status_update(int fld, genericptr_t ptr, int chg,
                                 int percent, int color,
                                 unsigned long *colormasks)
{
	if (fld >= 0 && fld < MAXBLSTATS) {
		/* the colour, without attributes; a rule with only attributes
		 * (inverse, bold) leaves NO_COLOR */
		status_fld_clr[fld] = color & 0xff;
		if (status_fld_clr[fld] >= CLR_MAX)
			status_fld_clr[fld] = NO_COLOR;
	}
	genl_status_update(fld, ptr, chg, percent, color, colormasks);
	if (fld == BL_FLUSH || fld == BL_RESET)
		status_colour();
	frame_dirty = TRUE;
}

/* Fatal errors (pocket_fatal): on screen, until a button is pressed. */
void win_pocket_fatal(const char *msg)
{
	uint32_t start = hal_ticks_ms();

	if (!palette[CLR_WHITE])
		init_palette();
	log_message(msg);
	log_message("Press any button.");
	overlay = NULL;
	cur_ctx = CTX_MORE;
	render();
	while (hal_ticks_ms() - start < 300)
		(void) hal_buttons();
	while (!hal_buttons() && !hal_quit_requested())
		hal_sleep_ms(10);
}

/* --- the procs table ------------------------------------------------------- */

struct window_procs shim_procs = {
	"pocket", wp_shim,
	WC_COLOR | WC_HILITE_PET | WC_INVERSE,
	/* status field by field (pocket_status_update), with the colours of
	 * the player's hilite_status rules */
	WC2_FLUSH_STATUS | WC2_HILITE_STATUS,
	{ 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1 }, /* has_color */
	pocket_init_nhwindows, genl_player_selection, pocket_askname,
	pocket_get_nh_event, pocket_exit_nhwindows, pocket_suspend_nhwindows,
	pocket_resume_nhwindows, pocket_create_nhwindow, pocket_clear_nhwindow,
	pocket_display_nhwindow, pocket_destroy_nhwindow, pocket_curs,
	pocket_putstr, genl_putmixed, pocket_display_file, pocket_start_menu,
	pocket_add_menu, pocket_end_menu, pocket_select_menu, genl_message_menu,
	pocket_mark_synch, pocket_wait_synch,
#ifdef CLIPPING
	pocket_cliparound,
#endif
#ifdef POSITIONBAR
	donull,
#endif
	pocket_print_glyph, pocket_raw_print, pocket_raw_print_bold,
	pocket_nhgetch, pocket_nh_poskey, pocket_nhbell, pocket_doprev_message,
	pocket_yn_function, pocket_getlin, pocket_get_ext_cmd, pocket_number_pad,
	pocket_delay_output,
#ifdef CHANGE_COLOR
	donull, donull,
#endif
	pocket_outrip, genl_preference_update, genl_getmsghistory,
	genl_putmsghistory, genl_status_init, genl_status_finish,
	genl_status_enablefield, pocket_status_update, genl_can_suspend_no,
	pocket_update_inventory, pocket_ctrl_nhwindow,
};
