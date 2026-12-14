/*
 * pocket-sys.c - the platform functions NetHack expects from its port
 * (what sys/unix/unixmain.c, unixunix.c and sys/share/unixtty.c provide on
 * Unix), for a single-player handheld with no shell, users or terminal.
 *
 * Compiled with NetHack's headers and with vfs-redirect.h (see Makefile),
 * so the file calls below go to the RAM file system.
 */
#include "hack.h"
#include "dlb.h"

#include "pocket.h"

/* --- names and files ---------------------------------------------------- */

/* Make a character name safe as a file name (as on Unix). */
void regularize(char *s)
{
	char *lp;

	while ((lp = strchr(s, '.')) != 0 || (lp = strchr(s, '/')) != 0
	       || (lp = strchr(s, ' ')) != 0)
		*lp = '_';
}

void append_slash(char *name)
{
	char *ptr;

	if (!*name)
		return;
	ptr = name + (strlen(name) - 1);
	if (*ptr != '/') {
		*++ptr = '/';
		*++ptr = '\0';
	}
}

boolean file_exists(const char *path)
{
	struct stat sb;

	return stat(path, &sb) == 0;
}

/* No login name: the character's name comes from the name prompt. */
boolean whoami(void)
{
	return FALSE;
}

/*
 * One game at a time, named after the character. A lock file left behind
 * means the Pocket was switched off mid-game (it gives no warning): the
 * game is then rebuilt from its checkpoint (the lock file plus level files)
 * with NetHack's own recovery, without asking.
 */
void getlock(void)
{
	const char *fq_lock;
	int fd;

	Sprintf(gl.lock, "%s", svp.plname);
	regularize(gl.lock);
	set_levelfile_name(gl.lock, 0);
	fq_lock = fqname(gl.lock, LEVELPREFIX, 0);

	if ((fd = open(fq_lock, O_RDONLY)) >= 0) {
		(void) close(fd);
		if (recover_savefile() && program_state.in_self_recover) {
			set_levelfile_name(gl.lock, 0);
			fq_lock = fqname(gl.lock, LEVELPREFIX, 0);
		} else {
			/* Unrecoverable: start over rather than refuse to play. */
			pocket_log("could not recover %s; starting a new game", gl.lock);
			delete_levelfile(0);
		}
	}

	fd = creat(fq_lock, FCMASK);
	if (fd == -1)
		error("cannot create lock file (%s).", fq_lock);
	if (write(fd, (genericptr_t) &svh.hackpid, sizeof svh.hackpid)
	    != sizeof svh.hackpid)
		error("cannot write lock (%s)", fq_lock);
	if (close(fd) == -1)
		error("cannot close lock (%s)", fq_lock);
}

/* --- modes and odds and ends ------------------------------------------- */

/* Debug mode stays out of the Pocket build; explore mode is allowed. */
boolean authorize_wizard_mode(void)
{
	iflags.wiz_error_flag = TRUE;
	return FALSE;
}

boolean authorize_explore_mode(void)
{
	return TRUE;
}

int dosh(void)
{
	pline("There is no shell on this machine.");
	return ECMD_OK;
}

void port_insert_pastebuf(char *buf)
{
	(void) buf;
}

void intron(void)
{
}

void introff(void)
{
}

/* NetHack's crash reports want a per-install id; there is none here. */
void get_nhuuid(void)
{
}

void free_nhuuid(void)
{
}

unsigned long sys_random_seed(void)
{
	return pocket_random_seed();
}

ATTRNORETURN void error(const char *s, ...)
{
	char buf[BUFSZ];
	va_list args;

	va_start(args, s);
	(void) vsnprintf(buf, sizeof buf, s, args);
	va_end(args);
	pocket_fatal(buf);
}
