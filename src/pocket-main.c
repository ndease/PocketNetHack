/*
 * pocket-main.c - entry point for PocketNetHack (simulator and hardware).
 *
 * Mounts the game data and the save image into the RAM file system, points
 * NetHack's file prefixes at them, and starts the game the way NetHack's
 * Unix main() does (sys/unix/unixmain.c), minus the parts about users,
 * terminals and command lines.
 */
#include "hack.h"
#include "dlb.h"

#include <setjmp.h>
#include <stdarg.h>

#include "zlib.h"

#include "hal.h"
#include "pocket.h"
#include "vfs.h"
#include "win-pocket.h"

/* Where the two storage blobs appear in the RAM file system (vfs.h). */
#define LIB_ROOT  "/lib"
#define USER_ROOT "/user"

void pocket_log(const char *fmt, ...)
{
	va_list args;

	va_start(args, fmt);
	vfprintf(stderr, fmt, args);
	va_end(args);
	fputc('\n', stderr);
}

/*
 * Store /user if anything in it changed. Called whenever the game waits for
 * input (so after every level change, save and checkpoint) and on exit;
 * vfs_dirty() is false while a file there is still open for writing.
 */
/*
 * The save slot holds a one-file archive: PACK_ROOT/user.z, the archive of
 * USER_ROOT compressed with zlib. NetHack's checkpoint keeps every level
 * of the game as its own uncompressed file, so a long game would not fit
 * the 256 KB slot uncompressed; level files compress about 5 to 1. The
 * outer archive keeps the HAL's view of the slot (a .pak whose header
 * gives its length) unchanged.
 */
#define PACK_ROOT "/pack"
#define PACK_FILE PACK_ROOT "/user.z"

void pocket_persist(void)
{
	uint8_t *image = NULL, *outer = NULL;
	Bytef *z = NULL;
	uLongf zlen;
	size_t len, olen = 0;
	FILE *f;

	if (!vfs_dirty()) return;
	len = vfs_pack(USER_ROOT, &image);
	vfs_mark_clean();
	if (!len) goto fail;
	zlen = compressBound(len);
	z = malloc(4 + zlen);
	if (!z) goto fail;
	/* The uncompressed length first, little-endian, for uncompress(). */
	z[0] = len & 0xff;
	z[1] = (len >> 8) & 0xff;
	z[2] = (len >> 16) & 0xff;
	z[3] = (len >> 24) & 0xff;
	if (compress2(z + 4, &zlen, image, len, Z_BEST_COMPRESSION) != Z_OK)
		goto fail;
	vfs_mkdir(PACK_ROOT, 0755);   /* fails harmlessly if it exists */
	f = vfs_fopen(PACK_FILE, "wb");
	if (!f) goto fail;
	if (fwrite(z, 1, 4 + zlen, f) != 4 + zlen) {
		fclose(f);
		goto fail;
	}
	fclose(f);
	olen = vfs_pack(PACK_ROOT, &outer);
	vfs_unlink(PACK_FILE);
	if (!olen || !hal_save_commit(outer, olen))
		goto fail;
	free(outer);
	free(z);
	free(image);
	win_pocket_save_status(TRUE);
	return;

fail:
	pocket_log("Could not store the save data!");
	free(outer);
	free(z);
	free(image);
	/* The player must know: the game would carry on as if saved. */
	win_pocket_save_status(FALSE);
}

/* Mount the save slot's image at USER_ROOT. The uncompressed image stays
 * allocated for the whole run (the file system reads it in place). */
static bool mount_save(const void *data, size_t len)
{
	FILE *f;
	long zlen;
	uint8_t *z;
	Bytef *image;
	uLongf ilen;
	bool ok = false;

	if (!vfs_mount(PACK_ROOT, data, len))
		return false;
	f = vfs_fopen(PACK_FILE, "rb");
	if (!f)  /* an uncompressed image, as the first versions wrote */
		return vfs_mount(USER_ROOT, data, len);
	fseek(f, 0, SEEK_END);
	zlen = ftell(f);
	fseek(f, 0, SEEK_SET);
	z = zlen > 4 ? malloc(zlen) : NULL;
	if (z && fread(z, 1, zlen, f) == (size_t) zlen) {
		ilen = z[0] | (z[1] << 8) | ((uLong) z[2] << 16)
		       | ((uLong) z[3] << 24);
		image = malloc(ilen);
		if (image && uncompress(image, &ilen, z + 4, zlen - 4) == Z_OK)
			ok = vfs_mount(USER_ROOT, image, ilen);
		if (!ok)
			free(image);
	}
	free(z);
	fclose(f);
	vfs_unlink(PACK_FILE);
	return ok;
}

unsigned long pocket_random_seed(void)
{
	unsigned long seed = hal_unix_time();

	/* No clock set: mix in how long the title screen was shown. */
	return seed * 2654435761u ^ hal_ticks_ms();
}

void pocket_fatal(const char *msg)
{
	pocket_log("fatal: %s", msg);
	win_pocket_fatal(msg);
	pocket_persist();
	hal_shutdown();
	exit(EXIT_FAILURE);
}

static void at_exit(void)
{
	pocket_persist();
	hal_shutdown();
}

/* Mount the game data and the save image into the RAM file system. */
static void init_storage(void)
{
	const void *data;
	size_t len;

	struct vfs_stat st;

	data = hal_game_data(&len);
	if (!data || !vfs_mount("/", data, len) || vfs_stat(LIB_ROOT "/data", &st))
		pocket_fatal("The game data is missing or damaged.");

	vfs_mkdir(USER_ROOT, 0755);
	data = hal_save_data(&len);
	if (data && !mount_save(data, len))
		pocket_log("The save data is damaged; starting without it.");
	vfs_mkdir(USER_ROOT "/save", 0755);   /* NetHack's saved games */
	vfs_set_persistent(USER_ROOT);

	/* Like Unix NetHack's chdir() to its playground: the few files it
	 * opens by bare name (sysconf) are found in the game data. */
	vfs_chdir(LIB_ROOT);
}

/* NOCWD_ASSUMPTIONS: every file NetHack opens goes through one of these. */
static void set_prefixes(void)
{
	int i;

	for (i = 0; i < PREFIX_COUNT; i++) {
		const char *root = USER_ROOT "/";

		if (i == HACKPREFIX || i == DATAPREFIX || i == SYSCONFPREFIX)
			root = LIB_ROOT "/";
		gf.fqn_prefix[i] = dupstr(root);
	}
}

/* The last character played, so a restart goes straight back to it
 * instead of asking for a name. */
#define LASTNAME_FILE USER_ROOT "/lastname"

static void load_last_name(void)
{
	FILE *f = vfs_fopen(LASTNAME_FILE, "r");
	char buf[PL_NSIZ];

	if (!f)
		return;
	if (fgets(buf, sizeof buf, f)) {
		buf[strcspn(buf, "\r\n")] = '\0';
		if (*buf)
			Strcpy(svp.plname, buf);
	}
	fclose(f);
}

static void save_last_name(void)
{
	FILE *f = vfs_fopen(LASTNAME_FILE, "w");

	if (f) {
		fprintf(f, "%s\n", svp.plname);
		fclose(f);
	}
}

/* Where a new game starts after one ends (pocket_exit). */
static jmp_buf new_game;

void pocket_exit(int status)
{
	if (program_state.gameover && !program_state.panicking) {
		/* nh_terminate() has already freed the game's memory. */
		win_pocket_game_over();
		pocket_persist();
		longjmp(new_game, 1);
	}
	exit(status);
}

/* NetHack's Unix install creates these empty; NetHack only appends. */
static void make_score_files(void)
{
	static const char *const names[] = { "record", "logfile", "xlogfile" };
	char path[64];
	struct vfs_stat st;
	FILE *f;
	size_t i;

	for (i = 0; i < SIZE(names); i++) {
		Snprintf(path, sizeof path, "%s/%s", USER_ROOT, names[i]);
		if (vfs_stat(path, &st) && (f = vfs_fopen(path, "w")) != 0)
			fclose(f);
	}
}

/*
 * The player's options: NetHack reads $HOME/.nethackrc at each start, so
 * HOME is the persistent USER_ROOT. #saveoptions writes the current
 * options there.
 */
#define RC_FILE USER_ROOT "/.nethackrc"

static void make_rc_file(void)
{
	struct vfs_stat st;
	FILE *f;

	if (!vfs_stat(RC_FILE, &st) || !(f = vfs_fopen(RC_FILE, "w")))
		return;
	fputs("# PocketNetHack options, read at each start.\n"
	      "# #saveoptions (Start, then saveoptions) writes the current\n"
	      "# options here.\n", f);
	fclose(f);
}

/* Does the options file set the tutorial option either way? */
static boolean rc_sets_tutorial(void)
{
	FILE *f = vfs_fopen(RC_FILE, "r");
	char line[BUFSZ];
	boolean found = FALSE;

	if (!f)
		return FALSE;
	while (!found && fgets(line, sizeof line, f))
		found = *line != '#' && strstri(line, "tutorial") != 0;
	fclose(f);
	return found;
}

/* NetHack offers its tutorial at every new game unless the options file
 * decides; on the Pocket the question comes once, with the first game. */
static void tutorial_asked(void)
{
	FILE *f;

	if (rc_sets_tutorial() || !(f = vfs_fopen(RC_FILE, "a")))
		return;
	fputs("OPTIONS=!tutorial\n", f);
	fclose(f);
}

/*
 * NetHack gives the object glyphs the tiles of their shuffled descriptions
 * at each new game and restore (o_init.c, shuffle_tiles), in place, as a
 * process plays one game. This one plays on after a game ends
 * (pocket_exit), so each game starts from tile.c's numbers again.
 */
extern glyph_map glyphmap[MAX_GLYPH];   /* tile.c */

static void reset_tile_numbers(void)
{
	static short orig[MAX_GLYPH];
	static boolean saved;
	int i;

	for (i = 0; i < MAX_GLYPH; i++)
		if (saved)
			glyphmap[i].tileidx = orig[i];
		else
			orig[i] = glyphmap[i].tileidx;
	saved = TRUE;
}

int main(int argc, char *argv[])
{
	static boolean storage_ready, game_ended;
	NHFILE *nhfp;
	boolean resuming;

	if (!hal_init()) {
		fprintf(stderr, "Could not initialise the display\n");
		return 1;
	}
	atexit(at_exit);

	if (setjmp(new_game))
		game_ended = TRUE;   /* back from pocket_exit() */
	resuming = FALSE;

	/* Everything from here runs again for each new game: early_init()
	 * resets all of NetHack's global state. */
	reset_tile_numbers();
	early_init(argc, argv);
	gh.hname = "nethack";
	svh.hackpid = 1;   /* one game at a time; the lock file records it */

	choose_windows(DEFAULT_WINDOW_SYS);
	if (!storage_ready) {
		init_storage();
		make_score_files();
		make_rc_file();
		setenv("HOME", USER_ROOT, 1);
		unsetenv("NETHACKOPTIONS");   /* the simulator's environment */
		storage_ready = TRUE;
	}
	set_prefixes();

	initoptions();
	init_nhwindows(&argc, argv);

	/* plnamesuffix() asks for a name (askname) when there is none: at the
	 * first start, and after a game ends, offering the last name. */
	load_last_name();
	if (game_ended) {
		Strcpy(win_pocket_default_name, svp.plname);
		svp.plname[0] = '\0';
	}
	set_playmode();
	plnamesuffix();

	dlb_init();
	vision_init();
	init_sound_disp_gamewindows();

	getlock();
	if ((nhfp = restore_saved_game()) != 0) {
		pline("Restoring save file...");
		mark_synch();
		if (dorecover(nhfp)) {
			resuming = TRUE;
			if (program_state.in_self_recover)
				program_state.in_self_recover = FALSE;
		}
	}
	if (!resuming) {
		player_selection();
		newgame();
		tutorial_asked();
	}
	save_last_name();

	/* moveloop() never returns; the game ends through nh_terminate(). */
	moveloop(resuming);
	return 0;
}
