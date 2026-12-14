/*
 * vfs.h - the RAM file system NetHack runs on.
 *
 * The Pocket gives a core no general file system, so all of NetHack's file
 * access goes through this small in-memory one instead (the simulator uses
 * it too, so the hardware path is the one that gets played and tested):
 *
 *   /lib   the game data, mounted read-only-in-place from a .pak archive
 *          that an APF data slot loads into SDRAM (tools/mkpak.py).
 *   /user  level files, saves, scores and options. Mounted from the save image, and packed
 *          back into an image with vfs_pack() whenever it changes; the HAL
 *          stores that image (a nonvolatile data slot on the Pocket, a file
 *          in the simulator).
 *
 * Files mounted from an archive point straight into it; a file is copied to
 * the heap the first time it is written. Paths are '/'-separated; '.', '..'
 * and repeated separators are resolved; relative paths start from the
 * current directory (vfs_chdir), as NetHack expects after its chdir().
 *
 * NetHack reaches this through vfs-redirect.h, which the Makefile
 * force-includes into the few NetHack sources that touch files (files.c,
 * cfgfiles.c, sfstruct.c...): it renames their stdio-open, POSIX descriptor
 * and dirent calls to the vfs_* functions below. Files opened with fopen
 * are real stdio FILEs (funopen/fopencookie), so stdio calls on them need
 * no renaming.
 */
#ifndef POCKET_VFS_H
#define POCKET_VFS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/stat.h>

/* macOS defines st_mtime as a macro for st_mtimespec.tv_sec, which would
 * rename struct vfs_stat's field; files using vfs.h go without it. */
#undef st_mtime

/* Mount every entry of a .pak archive under 'prefix' ("/lib"). The archive
 * must stay valid and unchanged for as long as the files are in use.
 * Returns false (and mounts nothing) if the archive is malformed. */
bool vfs_mount(const char *prefix, const void *pak, size_t len);

/* Size of the archive at 'pak' from its header, or 0 if there is no valid
 * header there (an empty or never-written save slot). */
size_t vfs_pak_size(const void *pak, size_t avail);

/* Writes under 'prefix' make vfs_dirty() true. One prefix at a time. */
void vfs_set_persistent(const char *prefix);

/* True when the persistent tree changed and no file in it is open for
 * writing, i.e. now is a consistent moment to save it. */
bool vfs_dirty(void);
void vfs_mark_clean(void);

/* Pack every directory and file under 'prefix' into a new malloc'd archive
 * (paths relative to prefix). Returns its length, 0 on allocation failure. */
size_t vfs_pack(const char *prefix, uint8_t **out);

/* Drop every file and directory (for tests). */
void vfs_reset(void);

/* Bytes of heap held by written files (for the memory budget). */
size_t vfs_heap_bytes(void);

/* --- The calls vfs-redirect.h maps the C library names onto. --- */

struct vfs_stat {
	unsigned st_mode;   /* S_IFDIR or S_IFREG, as in <sys/stat.h> */
	long st_size;
	long st_mtime;      /* a change counter, not wall-clock time */
};

struct vfs_dirent {
	char d_name[256];
};

typedef struct vfs_dir VFS_DIR;

FILE *vfs_fopen(const char *path, const char *mode);
int vfs_open(const char *path, int flags, ...);
int vfs_creat(const char *path, unsigned mode);
long vfs_read(int fd, void *buf, size_t len);
long vfs_write(int fd, const void *buf, size_t len);
long vfs_lseek(int fd, long off, int whence);
int vfs_close(int fd);
FILE *vfs_fdopen(int fd, const char *mode);
int vfs_unlink(const char *path);
int vfs_access(const char *path, int mode);
int vfs_chmod(const char *path, unsigned mode);

/* fcntl() on a descriptor. Only one program uses the RAM file system, so
 * record locks (F_SETLK, F_SETLKW) always succeed and F_GETLK finds none;
 * other commands fail with EINVAL. Descriptors below the RAM file system's
 * go to the C library's fcntl(). */
int vfs_fcntl(int fd, int cmd, ...);
int vfs_stat(const char *path, struct vfs_stat *st);
int vfs_remove(const char *path);
int vfs_rename(const char *from, const char *to);
int vfs_mkdir(const char *path, unsigned mode);
/* Where relative paths start (the root at first), like chdir(). */
int vfs_chdir(const char *path);
VFS_DIR *vfs_opendir(const char *path);
struct vfs_dirent *vfs_readdir(VFS_DIR *dir);
int vfs_closedir(VFS_DIR *dir);

#endif
