/*
 * Unit tests for the RAM file system (src/vfs.c).
 * Build and run with `make test`.
 */
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "vfs.h"

static int failures, checks;

#define CHECK(cond) do { \
	checks++; \
	if (!(cond)) { failures++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); } \
} while (0)

static bool write_file(const char *path, const char *mode, const char *text)
{
	FILE *f = vfs_fopen(path, mode);
	bool ok;

	if (!f) return false;
	ok = fputs(text, f) >= 0;
	return fclose(f) == 0 && ok;
}

/* Whole file as a string, or "<missing>". */
static const char *read_file(const char *path)
{
	static char buf[4096];
	FILE *f = vfs_fopen(path, "rb");
	size_t n;

	if (!f) return "<missing>";
	n = fread(buf, 1, sizeof(buf) - 1, f);
	buf[n] = '\0';
	fclose(f);
	return buf;
}

static bool is_dir(const char *path)
{
	struct vfs_stat st;
	return vfs_stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_file(const char *path)
{
	struct vfs_stat st;
	return vfs_stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static void setup(void)
{
	vfs_reset();
	vfs_mkdir("/user", 0755);
	vfs_mkdir("/user/save", 0755);
}

static void test_write_read(void)
{
	FILE *f;
	char buf[16] = {0};

	setup();
	CHECK(write_file("/user/a.txt", "w", "hello"));
	CHECK(!strcmp(read_file("/user/a.txt"), "hello"));
	CHECK(write_file("/user/a.txt", "a", " world"));
	CHECK(!strcmp(read_file("/user/a.txt"), "hello world"));
	CHECK(write_file("/user/a.txt", "w", "new"));
	CHECK(!strcmp(read_file("/user/a.txt"), "new"));

	/* Seeking, including past the end (the gap reads as zeros). */
	f = vfs_fopen("/user/a.txt", "r+");
	CHECK(f != NULL);
	if (f) {
		CHECK(fseek(f, 1, SEEK_SET) == 0);
		CHECK(fread(buf, 1, 2, f) == 2 && !memcmp(buf, "ew", 2));
		CHECK(fseek(f, 5, SEEK_SET) == 0);
		CHECK(fputc('!', f) == '!');
		CHECK(fseek(f, 0, SEEK_END) == 0 && ftell(f) == 6);
		fclose(f);
	}
	f = vfs_fopen("/user/a.txt", "rb");
	if (f) {
		CHECK(fread(buf, 1, 6, f) == 6 && !memcmp(buf, "new\0\0!", 6));
		fclose(f);
	}

	/* A large write grows the buffer. */
	f = vfs_fopen("/user/big", "wb");
	if (f) {
		int i;
		for (i = 0; i < 100000; i++) fputc('a' + i % 26, f);
		fclose(f);
	}
	{
		struct vfs_stat st;
		CHECK(vfs_stat("/user/big", &st) == 0 && st.st_size == 100000);
	}
}

static void test_paths_and_errors(void)
{
	setup();
	CHECK(write_file("/user/save/x", "w", "x"));
	CHECK(is_file("user/save/x"));
	CHECK(is_file("//user/./save/../save//x"));
	CHECK(is_dir("/user/save/"));
	CHECK(is_dir("/"));

	errno = 0;
	CHECK(vfs_fopen("/user/none", "r") == NULL && errno == ENOENT);
	CHECK(vfs_fopen("/user/nodir/file", "w") == NULL && errno == ENOENT);
	CHECK(vfs_fopen("/user/save", "r") == NULL && errno == EISDIR);
	CHECK(vfs_mkdir("/user/save", 0755) == -1 && errno == EEXIST);
	CHECK(vfs_mkdir("/no/parent", 0755) == -1 && errno == ENOENT);
	CHECK(vfs_remove("/user/save") == -1 && errno == ENOTEMPTY);
	CHECK(vfs_opendir("/user/save/x") == NULL);
}

/* What z-file.c does for savefiles: O_EXCL create, fdopen, rename over. */
static void test_savefile_dance(void)
{
	int fd;
	FILE *f;

	setup();
	CHECK(write_file("/user/save/PLAYER", "wb", "old"));
	fd = vfs_open("/user/save/PLAYER.new", O_CREAT | O_EXCL | O_WRONLY, 0600);
	CHECK(fd >= 0);
	CHECK(vfs_open("/user/save/PLAYER.new", O_CREAT | O_EXCL | O_WRONLY, 0600) == -1
	      && errno == EEXIST);
	f = vfs_fdopen(fd, "wb");
	CHECK(f != NULL);
	if (f) {
		fputs("new", f);
		fclose(f);
	}
	CHECK(vfs_rename("/user/save/PLAYER", "/user/save/PLAYER.old") == 0);
	CHECK(vfs_rename("/user/save/PLAYER.new", "/user/save/PLAYER") == 0);
	CHECK(vfs_remove("/user/save/PLAYER.old") == 0);
	CHECK(!strcmp(read_file("/user/save/PLAYER"), "new"));
	CHECK(!is_file("/user/save/PLAYER.new"));
	CHECK(!is_file("/user/save/PLAYER.old"));

	/* Rename replaces an existing file. */
	CHECK(write_file("/user/b", "w", "b"));
	CHECK(write_file("/user/c", "w", "c"));
	CHECK(vfs_rename("/user/b", "/user/c") == 0);
	CHECK(!strcmp(read_file("/user/c"), "b") && !is_file("/user/b"));
}

static void test_remove_while_open(void)
{
	FILE *f;
	char buf[8] = {0};

	setup();
	CHECK(write_file("/user/t", "w", "keep"));
	f = vfs_fopen("/user/t", "r");
	CHECK(vfs_remove("/user/t") == 0);
	CHECK(!is_file("/user/t"));
	if (f) {
		CHECK(fread(buf, 1, 4, f) == 4 && !strcmp(buf, "keep"));
		fclose(f);
	}
}

static void test_dirs(void)
{
	VFS_DIR *d;
	struct vfs_dirent *e;
	int files = 0, dirs = 0, other = 0;

	setup();
	vfs_mkdir("/user/save/sub", 0755);
	write_file("/user/save/a", "w", "1");
	write_file("/user/save/b", "w", "2");
	write_file("/user/save/sub/c", "w", "3");
	d = vfs_opendir("/user/save");
	CHECK(d != NULL);
	while (d && (e = vfs_readdir(d))) {
		if (!strcmp(e->d_name, "a") || !strcmp(e->d_name, "b")) files++;
		else if (!strcmp(e->d_name, "sub")) dirs++;
		else other++;
	}
	vfs_closedir(d);
	CHECK(files == 2 && dirs == 1 && other == 0);

	/* Renaming a directory moves what is in it. */
	CHECK(vfs_rename("/user/save/sub", "/user/moved") == 0);
	CHECK(!strcmp(read_file("/user/moved/c"), "3"));
	CHECK(!is_dir("/user/save/sub"));
}

static void test_pack_and_mount(void)
{
	uint8_t *image, *copy;
	size_t len;
	struct vfs_stat st;

	setup();
	vfs_mkdir("/user/empty", 0755);
	write_file("/user/save/PLAYER", "wb", "savedata");
	write_file("/user/odd", "wb", "12345");   /* not a multiple of 4 */
	write_file("/lib-file", "wb", "outside");  /* not under /user */
	len = vfs_pack("/user", &image);
	CHECK(len > 16 && vfs_pak_size(image, len) == len);
	CHECK(vfs_pak_size(image, len - 1) == 0);

	/* Mount the image somewhere else; nothing outside /user came along. */
	copy = malloc(len);
	memcpy(copy, image, len);
	vfs_reset();
	CHECK(vfs_mount("/user", copy, len));
	CHECK(!strcmp(read_file("/user/save/PLAYER"), "savedata"));
	CHECK(!strcmp(read_file("/user/odd"), "12345"));
	CHECK(is_dir("/user/empty"));
	CHECK(!is_file("/lib-file") && !is_file("/user/lib-file"));
	CHECK(vfs_heap_bytes() == 0);   /* read in place, nothing copied */

	/* Writing copies the file out; the archive bytes are untouched. */
	CHECK(write_file("/user/odd", "a", "6"));
	CHECK(!strcmp(read_file("/user/odd"), "123456"));
	CHECK(memcmp(copy, image, len) == 0);
	CHECK(vfs_heap_bytes() > 0);
	CHECK(vfs_stat("/user/odd", &st) == 0 && st.st_mtime > 0);

	vfs_reset();
	free(copy);
	free(image);
}

static void test_bad_archives(void)
{
	uint8_t *image, *bad;
	size_t len;
	char *dots;

	setup();
	write_file("/user/save/PLAYER", "wb", "savedata");
	len = vfs_pack("/user", &image);
	bad = malloc(len);

	vfs_reset();
	memcpy(bad, image, len);
	bad[0] = 'X';
	CHECK(!vfs_mount("/user", bad, len));

	memcpy(bad, image, len);
	CHECK(!vfs_mount("/user", bad, len - 8));   /* truncated */

	memcpy(bad, image, len);
	bad[16 + 4] = 0xFF;                           /* data length too big */
	bad[16 + 5] = 0xFF;
	CHECK(!vfs_mount("/user", bad, len));

	/* A path that would climb out of the mount point. */
	memcpy(bad, image, len);
	dots = memmem(bad, len, "save/PLAYER", 11);
	CHECK(dots != NULL);
	if (dots) memcpy(dots, "../../PLAYE", 11);
	CHECK(!vfs_mount("/user", bad, len));

	/* Nothing was mounted by any of the failures. */
	CHECK(!is_dir("/user") && !is_file("/PLAYE"));
	CHECK(vfs_pak_size("", 0) == 0);

	free(bad);
	free(image);
}

static void test_dirty_tracking(void)
{
	FILE *f;

	setup();
	vfs_set_persistent("/user");
	CHECK(!vfs_dirty());

	vfs_mkdir("/elsewhere", 0755);
	write_file("/elsewhere/x", "w", "x");
	CHECK(!vfs_dirty());

	/* Not reported while a persistent file is still open for writing. */
	f = vfs_fopen("/user/save/PLAYER", "wb");
	fputs("partial", f);
	fflush(f);
	CHECK(!vfs_dirty());
	fclose(f);
	CHECK(vfs_dirty());
	vfs_mark_clean();
	CHECK(!vfs_dirty());

	/* Reading does not dirty; removing and renaming do. */
	read_file("/user/save/PLAYER");
	CHECK(!vfs_dirty());
	CHECK(vfs_rename("/user/save/PLAYER", "/user/save/P2") == 0);
	CHECK(vfs_dirty());
	vfs_mark_clean();
	CHECK(vfs_remove("/user/save/P2") == 0);
	CHECK(vfs_dirty());
}

static void test_descriptors(void)
{
	/* NetHack's level files: open/write/lseek/read/close on descriptors. */
	char buf[16];
	int fd, fd2;
	FILE *f;

	setup();
	fd = vfs_open("/user/lev.1", O_WRONLY | O_CREAT | O_TRUNC, 0660);
	CHECK(fd >= 0);
	CHECK(vfs_write(fd, "abcdef", 6) == 6);
	CHECK(vfs_close(fd) == 0);
	CHECK(vfs_close(fd) == -1);                    /* closed twice */

	fd = vfs_open("/user/lev.1", O_RDONLY);
	CHECK(fd >= 0);
	CHECK(vfs_write(fd, "x", 1) == -1);            /* read-only */
	CHECK(vfs_lseek(fd, 0, SEEK_END) == 6);
	CHECK(vfs_lseek(fd, 2, SEEK_SET) == 2);
	CHECK(vfs_read(fd, buf, sizeof(buf)) == 4 && !memcmp(buf, "cdef", 4));
	CHECK(vfs_read(fd, buf, sizeof(buf)) == 0);    /* end of file */
	CHECK(vfs_close(fd) == 0);

	/* O_EXCL refuses an existing file (lock files rely on it). */
	CHECK(vfs_open("/user/lev.1", O_WRONLY | O_CREAT | O_EXCL, 0660) == -1);
	CHECK(vfs_open("/user/missing", O_RDONLY) == -1);

	/* creat, then buffer through stdio while still using the descriptor
	 * (NetHack's bufon/bufoff/bclose), sharing one file position. */
	fd = vfs_creat("/user/game.sav", 0660);
	CHECK(fd >= 0);
	CHECK(vfs_write(fd, "12", 2) == 2);
	f = vfs_fdopen(fd, "w");
	CHECK(f != NULL);
	fputs("34", f);
	fflush(f);
	CHECK(vfs_write(fd, "56", 2) == 2);
	fclose(f);                                     /* closes fd as well */
	CHECK(vfs_write(fd, "x", 1) == -1);
	CHECK(strcmp(read_file("/user/game.sav"), "123456") == 0);

	/* close() on the descriptor leaves the FILE working. */
	fd = vfs_open("/user/game.sav", O_WRONLY | O_APPEND);
	f = vfs_fdopen(fd, "a");
	CHECK(f != NULL && vfs_close(fd) == 0);
	fputs("7", f);
	fclose(f);
	CHECK(strcmp(read_file("/user/game.sav"), "1234567") == 0);

	/* Two descriptors on one file share its contents. */
	fd = vfs_open("/user/game.sav", O_RDWR);
	fd2 = vfs_open("/user/game.sav", O_RDONLY);
	CHECK(fd >= 0 && fd2 >= 0 && fd != fd2);
	CHECK(vfs_lseek(fd, 0, SEEK_END) == 7 && vfs_write(fd, "8", 1) == 1);
	CHECK(vfs_read(fd2, buf, sizeof(buf)) == 8 && !memcmp(buf, "12345678", 8));
	vfs_close(fd);
	vfs_close(fd2);

	CHECK(vfs_unlink("/user/game.sav") == 0 && !is_file("/user/game.sav"));
	CHECK(vfs_unlink("/user") == -1);              /* a directory */
	CHECK(vfs_access("/user/lev.1", 0) == 0 && vfs_access("/user/no", 0) == -1);
}

static void test_fcntl(void)
{
	struct flock fl;
	int fd;

	setup();
	fd = vfs_open("/user/record", O_RDWR | O_CREAT, 0644);
	CHECK(fd >= 0);
	memset(&fl, 0, sizeof fl);
	fl.l_type = F_WRLCK;
	CHECK(vfs_fcntl(fd, F_SETLK, &fl) == 0);        /* lock: always granted */
	CHECK(vfs_fcntl(fd, F_SETLKW, &fl) == 0);
	CHECK(vfs_fcntl(fd, F_GETLK, &fl) == 0 && fl.l_type == F_UNLCK);
	fl.l_type = F_UNLCK;
	CHECK(vfs_fcntl(fd, F_SETLK, &fl) == 0);
	CHECK(vfs_fcntl(fd, F_GETFL, 0) == -1 && errno == EINVAL);
	CHECK(vfs_close(fd) == 0);
	CHECK(vfs_fcntl(fd, F_SETLK, &fl) == -1 && errno == EBADF);
}

static void test_chdir(void)
{
	setup();
	CHECK(write_file("/user/a.txt", "w", "hi"));
	CHECK(vfs_chdir("/nowhere") == -1);
	CHECK(vfs_chdir("/user/a.txt") == -1);         /* not a directory */
	CHECK(vfs_chdir("/user") == 0);
	CHECK(strcmp(read_file("a.txt"), "hi") == 0);  /* relative to /user */
	CHECK(write_file("save/b", "w", "x") && is_file("/user/save/b"));
	CHECK(strcmp(read_file("/user/a.txt"), "hi") == 0);
	CHECK(vfs_chdir("..") == 0 && is_file("user/a.txt"));
	vfs_chdir("/");
}

int main(void)
{
	test_write_read();
	test_paths_and_errors();
	test_savefile_dance();
	test_remove_while_open();
	test_dirs();
	test_pack_and_mount();
	test_bad_archives();
	test_dirty_tracking();
	test_descriptors();
	test_fcntl();
	test_chdir();
	vfs_reset();
	printf("%d checks, %d failures\n", checks, failures);
	return failures ? 1 : 0;
}
