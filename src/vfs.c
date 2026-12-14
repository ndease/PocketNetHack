/*
 * vfs.c - the RAM file system NetHack runs on. See vfs.h.
 *
 * A flat table of nodes keyed by normalised path ("lib/gamedata/x.txt", no
 * leading '/'; "" is the root). Directories are explicit nodes, so empty
 * ones survive vfs_pack(). The game keeps a few dozen files (data, one per
 * visited level, the save), so lookups are a linear scan.
 */
#include "vfs.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

#define PAK_HEADER 16
#define PAK_ENTRY 12
#define PAK_VERSION 1
#define PAK_FLAG_DIR 1
#define VFS_PATH_MAX 512
#define MAX_FDS 16
#define FD_BASE 1000    /* well clear of any real descriptor */

struct vnode {
	char *path;
	bool dir;
	const uint8_t *src;   /* contents inside a mounted archive, not owned */
	uint8_t *buf;         /* heap copy, once the file has been written */
	size_t size, cap;
	long mtime;
	int refs;             /* open FILEs and descriptors */
	bool unlinked;        /* removed while open: freed on last close */
};

struct vhandle {
	struct vnode *n;
	size_t pos;
	bool rd, wr, append;
	bool persistent;      /* counted in persist_writers */
	int fd_slot;          /* index in fds[] while a descriptor names it, or -1 */
	bool has_file;        /* a stdio FILE (fdopen) also uses it */
};

struct vfs_dir {
	char **names;
	size_t count, next;
	struct vfs_dirent ent;
};

static struct vnode **nodes;
static size_t n_nodes, cap_nodes;
static struct vhandle *fds[MAX_FDS];

static char persist[VFS_PATH_MAX];
static bool persist_set, dirty;
static int persist_writers;
static long change_clock;
static size_t heap_bytes;

/* ------------------------------------------------------------------ */
/* Paths */

static char cwd[VFS_PATH_MAX];   /* normalised; "" is the root */

/* Resolve '.', '..' and repeated '/'; drop leading and trailing '/'.
 * A relative path starts from the current directory (vfs_chdir). */
static bool normalise(const char *in, char *out, size_t len)
{
	size_t o = 0;
	const char *p = in;

	if (!in || len == 0) return false;
	if (*in != '/' && cwd[0]) {
		o = strlen(cwd);
		if (o + 1 > len) return false;
		memcpy(out, cwd, o);
	}
	while (*p) {
		const char *s;
		size_t n;

		while (*p == '/') p++;
		if (!*p) break;
		s = p;
		while (*p && *p != '/') p++;
		n = (size_t)(p - s);

		if (n == 1 && s[0] == '.') continue;
		if (n == 2 && s[0] == '.' && s[1] == '.') {
			while (o > 0 && out[o - 1] != '/') o--;
			if (o > 0) o--;
			continue;
		}
		if (o + (o ? 1 : 0) + n + 1 > len) return false;
		if (o) out[o++] = '/';
		memmove(out + o, s, n);   /* may normalise in place */
		o += n;
	}
	out[o] = '\0';
	return true;
}

/* Is 'path' inside directory 'dir' (strictly, or also equal)? */
static bool is_under(const char *path, const char *dir, bool or_equal)
{
	size_t len = strlen(dir);

	if (len == 0) return or_equal || path[0] != '\0';
	if (strncmp(path, dir, len) != 0) return false;
	return path[len] == '/' || (or_equal && path[len] == '\0');
}

static void parent_of(const char *path, char *out, size_t len)
{
	const char *slash = strrchr(path, '/');
	size_t n = slash ? (size_t)(slash - path) : 0;

	if (n >= len) n = len - 1;
	memcpy(out, path, n);
	out[n] = '\0';
}

/* ------------------------------------------------------------------ */
/* Nodes */

static struct vnode *find(const char *path)
{
	size_t i;

	for (i = 0; i < n_nodes; i++)
		if (strcmp(nodes[i]->path, path) == 0) return nodes[i];
	return NULL;
}

static bool has_children(const char *path)
{
	size_t i;

	for (i = 0; i < n_nodes; i++)
		if (is_under(nodes[i]->path, path, false)) return true;
	return false;
}

static bool is_dir(const char *path)
{
	struct vnode *n;

	if (path[0] == '\0') return true;
	n = find(path);
	return n ? n->dir : has_children(path);
}

static const uint8_t *contents(const struct vnode *n)
{
	return n->buf ? n->buf : n->src;
}

static struct vnode *add_node(const char *path, bool dir)
{
	struct vnode *n;

	if (n_nodes == cap_nodes) {
		size_t cap = cap_nodes ? cap_nodes * 2 : 128;
		struct vnode **grown = realloc(nodes, cap * sizeof(*nodes));

		if (!grown) return NULL;
		nodes = grown;
		cap_nodes = cap;
	}
	n = calloc(1, sizeof(*n));
	if (!n) return NULL;
	n->path = malloc(strlen(path) + 1);
	if (!n->path) {
		free(n);
		return NULL;
	}
	strcpy(n->path, path);
	n->dir = dir;
	nodes[n_nodes++] = n;
	return n;
}

static void free_node(struct vnode *n)
{
	if (n->buf) heap_bytes -= n->cap;
	free(n->buf);
	free(n->path);
	free(n);
}

static void unlink_node(struct vnode *n)
{
	size_t i;

	for (i = 0; i < n_nodes; i++) {
		if (nodes[i] == n) {
			nodes[i] = nodes[--n_nodes];
			break;
		}
	}
	if (n->refs > 0) n->unlinked = true;
	else free_node(n);
}

static void release(struct vnode *n)
{
	if (--n->refs == 0 && n->unlinked) free_node(n);
}

/* Something at 'path' changed: bump the clock, note persistent changes. */
static void touch(const char *path, struct vnode *n)
{
	change_clock++;
	if (n) n->mtime = change_clock;
	if (persist_set && is_under(path, persist, true)) dirty = true;
}

/* Make 'path' and every directory above it exist (used when mounting). */
static bool make_dirs(const char *path)
{
	char buf[VFS_PATH_MAX];
	size_t i, len = strlen(path);
	struct vnode *n;

	if (len >= sizeof(buf)) return false;
	memcpy(buf, path, len + 1);
	for (i = 1; i <= len; i++) {
		if (buf[i] != '/' && buf[i] != '\0') continue;
		buf[i] = '\0';
		n = find(buf);
		if (n && !n->dir) return false;
		if (!n && !add_node(buf, true)) return false;
		if (i < len) buf[i] = '/';
	}
	return true;
}

/* New empty file; its directory must already exist, as on a real disk. */
static struct vnode *create_file(const char *path)
{
	char dir[VFS_PATH_MAX];
	struct vnode *n;

	if (path[0] == '\0') {
		errno = EISDIR;
		return NULL;
	}
	parent_of(path, dir, sizeof(dir));
	if (!is_dir(dir)) {
		errno = ENOENT;
		return NULL;
	}
	n = add_node(path, false);
	if (!n) {
		errno = ENOMEM;
		return NULL;
	}
	touch(path, n);
	return n;
}

static void truncate_node(struct vnode *n)
{
	n->src = NULL;
	n->size = 0;
	touch(n->path, n);
}

/* Room for 'need' bytes in a heap buffer (copying archive contents). */
static bool reserve(struct vnode *n, size_t need)
{
	size_t cap;
	uint8_t *grown;

	if (n->buf && need <= n->cap) return true;
	cap = n->cap ? n->cap : 256;
	while (cap < need || cap < n->size) cap *= 2;
	grown = malloc(cap);
	if (!grown) return false;
	if (n->size) memcpy(grown, contents(n), n->size);
	if (n->buf) heap_bytes -= n->cap;
	free(n->buf);
	n->buf = grown;
	n->cap = cap;
	n->src = NULL;
	heap_bytes += cap;
	return true;
}

/* ------------------------------------------------------------------ */
/* Open files as stdio FILEs */

static long h_read(struct vhandle *h, char *buf, size_t len)
{
	size_t avail;

	if (!h->rd) {
		errno = EBADF;
		return -1;
	}
	avail = h->n->size > h->pos ? h->n->size - h->pos : 0;
	if (len > avail) len = avail;
	if (len) memcpy(buf, contents(h->n) + h->pos, len);
	h->pos += len;
	return (long)len;
}

static long h_write(struct vhandle *h, const char *buf, size_t len)
{
	struct vnode *n = h->n;
	size_t end;

	if (!h->wr) {
		errno = EBADF;
		return -1;
	}
	if (h->append) h->pos = n->size;
	end = h->pos + len;
	if (!reserve(n, end)) {
		errno = ENOSPC;
		return -1;
	}
	if (h->pos > n->size) memset(n->buf + n->size, 0, h->pos - n->size);
	memcpy(n->buf + h->pos, buf, len);
	h->pos = end;
	if (end > n->size) n->size = end;
	touch(n->path, n);
	return (long)len;
}

static long h_seek(struct vhandle *h, long off, int whence)
{
	long base = whence == SEEK_SET ? 0
		: whence == SEEK_CUR ? (long)h->pos : (long)h->n->size;

	if (base + off < 0) {
		errno = EINVAL;
		return -1;
	}
	h->pos = (size_t)(base + off);
	return (long)h->pos;
}

static int h_close(struct vhandle *h)
{
	if (h->persistent) persist_writers--;
	release(h->n);
	free(h);
	return 0;
}

/* fclose() on a FILE from vfs_fdopen also closes its descriptor, as on a
 * real system. */
static int file_close(struct vhandle *h)
{
	if (h->fd_slot >= 0) fds[h->fd_slot] = NULL;
	return h_close(h);
}

/* fopencookie(): glibc, and musl (openfpgaOS) with POCKET_FOPENCOOKIE. */
#if defined(__GLIBC__) || defined(POCKET_FOPENCOOKIE)
#ifdef __GLIBC__
typedef off64_t cookie_off_t;
#else
typedef off_t cookie_off_t;
#endif
static ssize_t c_read(void *c, char *b, size_t n) { return h_read(c, b, n); }
static ssize_t c_write(void *c, const char *b, size_t n)
{
	long r = h_write(c, b, n);
	return r < 0 ? 0 : r;
}
static int c_seek(void *c, cookie_off_t *off, int whence)
{
	long r = h_seek(c, (long)*off, whence);
	if (r < 0) return -1;
	*off = r;
	return 0;
}
static int c_close(void *c) { return file_close(c); }
#else
/* funopen(): macOS/BSD. */
static int c_read(void *c, char *b, int n) { return (int)h_read(c, b, (size_t)n); }
static int c_write(void *c, const char *b, int n) { return (int)h_write(c, b, (size_t)n); }
static fpos_t c_seek(void *c, fpos_t off, int whence) { return h_seek(c, (long)off, whence); }
static int c_close(void *c) { return file_close(c); }
#endif

static struct vhandle *new_handle(struct vnode *n, bool rd, bool wr,
                                  bool append)
{
	struct vhandle *h = calloc(1, sizeof(*h));

	if (!h) {
		errno = ENOMEM;
		return NULL;
	}
	h->n = n;
	h->rd = rd;
	h->wr = wr;
	h->append = append;
	h->persistent = wr && persist_set && is_under(n->path, persist, true);
	h->fd_slot = -1;
	n->refs++;
	if (h->persistent) persist_writers++;
	return h;
}

/* A stdio FILE over a handle; the FILE owns it (fclose closes it). */
static FILE *wrap_handle(struct vhandle *h)
{
	FILE *f;
	bool rd = h->rd, wr = h->wr;

#if defined(__GLIBC__) || defined(POCKET_FOPENCOOKIE)
	{
		cookie_io_functions_t io = { c_read, c_write, c_seek, c_close };
		f = fopencookie(h, rd && wr ? "r+" : wr ? "w" : "r", io);
	}
#else
	f = funopen(h, rd ? c_read : NULL, wr ? c_write : NULL, c_seek, c_close);
#endif
	return f;
}

static FILE *open_handle(struct vnode *n, bool rd, bool wr, bool append)
{
	struct vhandle *h = new_handle(n, rd, wr, append);
	FILE *f;

	if (!h) return NULL;
	f = wrap_handle(h);
	if (!f) h_close(h);
	return f;
}

/* Parse an fopen mode. */
static bool parse_mode(const char *mode, bool *rd, bool *wr, bool *append,
                       bool *create, bool *trunc)
{
	*rd = *wr = *append = *create = *trunc = false;
	switch (mode ? mode[0] : 0) {
	case 'r': *rd = true; break;
	case 'w': *wr = *create = *trunc = true; break;
	case 'a': *wr = *append = *create = true; break;
	default: return false;
	}
	if (strchr(mode, '+')) *rd = *wr = true;
	return true;
}

FILE *vfs_fopen(const char *path, const char *mode)
{
	char p[VFS_PATH_MAX];
	bool rd, wr, append, create, trunc;
	struct vnode *n;

	if (!parse_mode(mode, &rd, &wr, &append, &create, &trunc)) {
		errno = EINVAL;
		return NULL;
	}
	if (!normalise(path, p, sizeof(p))) {
		errno = ENAMETOOLONG;
		return NULL;
	}
	n = find(p);
	if (n && n->dir) {
		errno = EISDIR;
		return NULL;
	}
	if (!n) {
		if (!create || is_dir(p)) {
			errno = is_dir(p) ? EISDIR : ENOENT;
			return NULL;
		}
		n = create_file(p);
		if (!n) return NULL;
	} else if (trunc) {
		truncate_node(n);
	}
	return open_handle(n, rd, wr, append);
}

/* ------------------------------------------------------------------ */
/* Descriptors: open/read/write/lseek/close, as NetHack's save files use.
 * Numbers from FD_BASE up; lower ones (stdin...) go to the C library. */

static struct vhandle *fd_handle(int fd)
{
	if (fd < FD_BASE || fd >= FD_BASE + MAX_FDS || !fds[fd - FD_BASE]) {
		errno = EBADF;
		return NULL;
	}
	return fds[fd - FD_BASE];
}

int vfs_open(const char *path, int flags, ...)
{
	char p[VFS_PATH_MAX];
	struct vnode *n;
	struct vhandle *h;
	int i, acc = flags & O_ACCMODE;

	if (!normalise(path, p, sizeof(p))) {
		errno = ENAMETOOLONG;
		return -1;
	}
	for (i = 0; i < MAX_FDS && fds[i]; i++)
		;
	if (i == MAX_FDS) {
		errno = EMFILE;
		return -1;
	}
	n = find(p);
	if (n && (flags & O_CREAT) && (flags & O_EXCL)) {
		errno = EEXIST;
		return -1;
	}
	if (n && n->dir) {
		errno = EISDIR;
		return -1;
	}
	if (!n) {
		if (!(flags & O_CREAT)) {
			errno = ENOENT;
			return -1;
		}
		n = create_file(p);
		if (!n) return -1;
	} else if (flags & O_TRUNC) {
		truncate_node(n);
	}
	h = new_handle(n, acc != O_WRONLY, acc != O_RDONLY,
	               (flags & O_APPEND) != 0);
	if (!h) return -1;
	h->fd_slot = i;
	fds[i] = h;
	return FD_BASE + i;
}

int vfs_creat(const char *path, unsigned mode)
{
	(void)mode;
	return vfs_open(path, O_WRONLY | O_CREAT | O_TRUNC);
}

long vfs_read(int fd, void *buf, size_t len)
{
	struct vhandle *h;

	if (fd < FD_BASE) return (long)read(fd, buf, len);
	h = fd_handle(fd);
	return h ? h_read(h, buf, len) : -1;
}

long vfs_write(int fd, const void *buf, size_t len)
{
	struct vhandle *h;

	if (fd < FD_BASE) return (long)write(fd, buf, len);
	h = fd_handle(fd);
	return h ? h_write(h, buf, len) : -1;
}

long vfs_lseek(int fd, long off, int whence)
{
	struct vhandle *h;

	if (fd < FD_BASE) return (long)lseek(fd, off, whence);
	h = fd_handle(fd);
	return h ? h_seek(h, off, whence) : -1;
}

int vfs_close(int fd)
{
	struct vhandle *h;

	if (fd < FD_BASE) return close(fd);
	h = fd_handle(fd);
	if (!h) return -1;
	fds[fd - FD_BASE] = NULL;
	h->fd_slot = -1;
	/* A FILE made with vfs_fdopen still uses it until fclose(). */
	return h->has_file ? 0 : h_close(h);
}

/* A stdio FILE over the descriptor's open file. Both stay usable and share
 * the file position (callers flush before switching, as on a real system);
 * fclose() closes the descriptor too. */
FILE *vfs_fdopen(int fd, const char *mode)
{
	bool rd, wr, append, create, trunc;
	struct vhandle *h = fd_handle(fd);
	FILE *f;

	if (!h) return NULL;
	if (!parse_mode(mode, &rd, &wr, &append, &create, &trunc)) {
		errno = EINVAL;
		return NULL;
	}
	if (h->has_file) {
		errno = EBUSY;
		return NULL;
	}
	f = wrap_handle(h);
	if (f) h->has_file = true;
	return f;
}

/* ------------------------------------------------------------------ */
/* Metadata and directories */

int vfs_stat(const char *path, struct vfs_stat *st)
{
	char p[VFS_PATH_MAX];
	struct vnode *n;

	if (!normalise(path, p, sizeof(p))) {
		errno = ENAMETOOLONG;
		return -1;
	}
	memset(st, 0, sizeof(*st));
	n = find(p);
	if (n) {
		st->st_mode = n->dir ? (S_IFDIR | 0755) : (S_IFREG | 0644);
		st->st_size = (long)n->size;
		st->st_mtime = n->mtime;
		return 0;
	}
	if (is_dir(p)) {
		st->st_mode = S_IFDIR | 0755;
		return 0;
	}
	errno = ENOENT;
	return -1;
}

int vfs_remove(const char *path)
{
	char p[VFS_PATH_MAX];
	struct vnode *n;

	if (!normalise(path, p, sizeof(p))) {
		errno = ENAMETOOLONG;
		return -1;
	}
	n = find(p);
	if (!n) {
		errno = has_children(p) ? ENOTEMPTY : ENOENT;
		return -1;
	}
	if (n->dir && has_children(p)) {
		errno = ENOTEMPTY;
		return -1;
	}
	touch(p, NULL);
	unlink_node(n);
	return 0;
}

int vfs_unlink(const char *path)
{
	struct vfs_stat st;

	if (vfs_stat(path, &st) == 0 && (st.st_mode & S_IFDIR)) {
		errno = EISDIR;
		return -1;
	}
	return vfs_remove(path);
}

int vfs_access(const char *path, int mode)
{
	struct vfs_stat st;

	(void)mode;
	return vfs_stat(path, &st);
}

int vfs_fcntl(int fd, int cmd, ...)
{
	va_list ap;
	void *arg;

	va_start(ap, cmd);
	arg = va_arg(ap, void *);
	va_end(ap);
	if (fd < FD_BASE)
		return fcntl(fd, cmd, arg);
	if (!fd_handle(fd))
		return -1;
	switch (cmd) {
	case F_SETLK:
	case F_SETLKW:
		return 0;
	case F_GETLK:
		((struct flock *)arg)->l_type = F_UNLCK;
		return 0;
	default:
		errno = EINVAL;
		return -1;
	}
}

int vfs_chmod(const char *path, unsigned mode)
{
	struct vfs_stat st;

	(void)mode;
	return vfs_stat(path, &st);
}

static bool set_path(struct vnode *n, const char *path)
{
	char *copy = malloc(strlen(path) + 1);

	if (!copy) return false;
	strcpy(copy, path);
	free(n->path);
	n->path = copy;
	return true;
}

int vfs_rename(const char *from, const char *to)
{
	char a[VFS_PATH_MAX], b[VFS_PATH_MAX], dir[VFS_PATH_MAX];
	struct vnode *src, *dst;
	size_t i, alen;

	if (!normalise(from, a, sizeof(a)) || !normalise(to, b, sizeof(b))) {
		errno = ENAMETOOLONG;
		return -1;
	}
	src = find(a);
	if (!src) {
		errno = ENOENT;
		return -1;
	}
	if (strcmp(a, b) == 0) return 0;
	if (src->dir && is_under(b, a, false)) {
		errno = EINVAL;
		return -1;
	}
	parent_of(b, dir, sizeof(dir));
	if (!is_dir(dir)) {
		errno = ENOENT;
		return -1;
	}
	dst = find(b);
	if (dst) {
		if (dst->dir != src->dir) {
			errno = dst->dir ? EISDIR : ENOTDIR;
			return -1;
		}
		if (dst->dir && has_children(b)) {
			errno = ENOTEMPTY;
			return -1;
		}
		unlink_node(dst);
	}

	/* Move a directory's contents along with it. */
	alen = strlen(a);
	if (src->dir) {
		for (i = 0; i < n_nodes; i++) {
			char moved[VFS_PATH_MAX];

			if (!is_under(nodes[i]->path, a, false)) continue;
			if (strlen(b) + strlen(nodes[i]->path + alen) + 1 > sizeof(moved)) {
				errno = ENAMETOOLONG;
				return -1;
			}
			strcpy(moved, b);
			strcat(moved, nodes[i]->path + alen);
			if (!set_path(nodes[i], moved)) {
				errno = ENOMEM;
				return -1;
			}
		}
	}
	if (!set_path(src, b)) {
		errno = ENOMEM;
		return -1;
	}
	touch(a, NULL);
	touch(b, src);
	return 0;
}

int vfs_chdir(const char *path)
{
	char p[VFS_PATH_MAX];

	if (!normalise(path, p, sizeof(p))) {
		errno = ENAMETOOLONG;
		return -1;
	}
	if (!is_dir(p)) {
		errno = find(p) ? ENOTDIR : ENOENT;
		return -1;
	}
	strcpy(cwd, p);
	return 0;
}

int vfs_mkdir(const char *path, unsigned mode)
{
	char p[VFS_PATH_MAX], dir[VFS_PATH_MAX];
	struct vnode *n;

	(void)mode;
	if (!normalise(path, p, sizeof(p))) {
		errno = ENAMETOOLONG;
		return -1;
	}
	if (p[0] == '\0' || find(p) || has_children(p)) {
		errno = EEXIST;
		return -1;
	}
	parent_of(p, dir, sizeof(dir));
	if (!is_dir(dir)) {
		errno = ENOENT;
		return -1;
	}
	n = add_node(p, true);
	if (!n) {
		errno = ENOMEM;
		return -1;
	}
	touch(p, n);
	return 0;
}

VFS_DIR *vfs_opendir(const char *path)
{
	char p[VFS_PATH_MAX];
	VFS_DIR *d;
	size_t i, j, plen;

	if (!normalise(path, p, sizeof(p))) {
		errno = ENAMETOOLONG;
		return NULL;
	}
	if (!is_dir(p)) {
		errno = find(p) ? ENOTDIR : ENOENT;
		return NULL;
	}
	d = calloc(1, sizeof(*d));
	if (d) d->names = calloc(n_nodes + 1, sizeof(char *));
	if (!d || !d->names) {
		free(d);
		errno = ENOMEM;
		return NULL;
	}

	/* Immediate children, each name once. */
	plen = strlen(p);
	for (i = 0; i < n_nodes; i++) {
		const char *rest, *slash;
		size_t len;

		if (!is_under(nodes[i]->path, p, false)) continue;
		rest = nodes[i]->path + plen + (plen ? 1 : 0);
		slash = strchr(rest, '/');
		len = slash ? (size_t)(slash - rest) : strlen(rest);
		if (len >= sizeof(d->ent.d_name)) continue;
		for (j = 0; j < d->count; j++)
			if (strlen(d->names[j]) == len && !strncmp(d->names[j], rest, len))
				break;
		if (j < d->count) continue;
		d->names[d->count] = malloc(len + 1);
		if (!d->names[d->count]) break;
		memcpy(d->names[d->count], rest, len);
		d->names[d->count][len] = '\0';
		d->count++;
	}
	return d;
}

struct vfs_dirent *vfs_readdir(VFS_DIR *d)
{
	if (!d || d->next >= d->count) return NULL;
	strcpy(d->ent.d_name, d->names[d->next++]);
	return &d->ent;
}

int vfs_closedir(VFS_DIR *d)
{
	size_t i;

	if (!d) return -1;
	for (i = 0; i < d->count; i++) free(d->names[i]);
	free(d->names);
	free(d);
	return 0;
}

/* ------------------------------------------------------------------ */
/* Archives */

static uint32_t get16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16
		| (uint32_t)p[3] << 24;
}
static void put16(uint8_t *p, uint32_t v) { p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF; }
static void put32(uint8_t *p, uint32_t v)
{
	p[0] = v & 0xFF; p[1] = (v >> 8) & 0xFF;
	p[2] = (v >> 16) & 0xFF; p[3] = (v >> 24) & 0xFF;
}
static size_t pad4(size_t n) { return (n + 3) & ~(size_t)3; }

/* Length, with NUL, of a node's path relative to a prefix of 'plen'. */
static size_t rel_len(const struct vnode *n, size_t plen)
{
	return strlen(n->path) - plen - (plen ? 1 : 0) + 1;
}

size_t vfs_pak_size(const void *pak, size_t avail)
{
	const uint8_t *p = pak;
	size_t total;

	if (!p || avail < PAK_HEADER || memcmp(p, "PKAR", 4) != 0
			|| get32(p + 4) != PAK_VERSION)
		return 0;
	total = get32(p + 12);
	return total >= PAK_HEADER && total <= avail ? total : 0;
}

/* An archive path is relative and never climbs out of its mount point. */
static bool safe_entry_path(const char *path, size_t len)
{
	const char *p = path;

	if (len == 0 || path[0] == '/' || memchr(path, '\0', len) != NULL)
		return false;
	while (p < path + len) {
		const char *end = memchr(p, '/', (size_t)(path + len - p));
		size_t n = end ? (size_t)(end - p) : (size_t)(path + len - p);

		if (n == 2 && p[0] == '.' && p[1] == '.') return false;
		if (!end) break;
		p = end + 1;
	}
	return true;
}

/* Walk the entries; with 'apply' false only validate. */
static bool walk_pak(const char *prefix, const uint8_t *p, size_t len, bool apply)
{
	size_t off = PAK_HEADER, i, count;

	if (vfs_pak_size(p, len) == 0) return false;
	len = get32(p + 12);
	count = get32(p + 8);
	for (i = 0; i < count; i++) {
		size_t plen, dlen;
		unsigned flags;
		const char *path;
		const uint8_t *data;

		if (off + PAK_ENTRY > len) return false;
		plen = get16(p + off);
		flags = get16(p + off + 2);
		dlen = get32(p + off + 4);
		off += PAK_ENTRY;
		if (plen < 2 || off + pad4(plen) > len || p[off + plen - 1] != '\0')
			return false;
		path = (const char *)p + off;
		off += pad4(plen);
		if (dlen > len - off) return false;
		data = p + off;
		off += pad4(dlen);
		if (off > len) off = len;   /* the last entry's padding is optional */

		if (!safe_entry_path(path, plen - 1)) return false;
		if (apply) {
			char full[VFS_PATH_MAX], dir[VFS_PATH_MAX];
			struct vnode *n;

			/* Absolute, so the current directory plays no part. */
			if (strlen(prefix) + plen + 2 > sizeof(full)) return false;
			strcpy(full, "/");
			strcat(full, prefix);
			strcat(full, "/");
			strcat(full, path);
			if (!normalise(full, full, sizeof(full))) return false;
			if (flags & PAK_FLAG_DIR) {
				if (!make_dirs(full)) return false;
				continue;
			}
			parent_of(full, dir, sizeof(dir));
			if (!make_dirs(dir)) return false;
			n = find(full);
			if (n && n->dir) return false;
			if (!n) n = add_node(full, false);
			if (!n) return false;
			if (n->buf) heap_bytes -= n->cap;
			free(n->buf);
			n->buf = NULL;
			n->cap = 0;
			n->src = data;
			n->size = dlen;
			n->mtime = 0;
		}
	}
	return true;
}

bool vfs_mount(const char *prefix, const void *pak, size_t len)
{
	char p[VFS_PATH_MAX];

	if (!normalise(prefix, p, sizeof(p))) return false;
	if (!walk_pak(p, pak, len, false)) return false;
	if (!make_dirs(p)) return false;
	return walk_pak(p, pak, len, true);
}

static int by_path(const void *a, const void *b)
{
	return strcmp((*(struct vnode * const *)a)->path,
	              (*(struct vnode * const *)b)->path);
}

size_t vfs_pack(const char *prefix, uint8_t **out)
{
	char p[VFS_PATH_MAX];
	struct vnode **list;
	size_t i, n = 0, total = PAK_HEADER, off, plen;
	uint8_t *blob;

	*out = NULL;
	if (!normalise(prefix, p, sizeof(p))) return 0;
	plen = strlen(p);
	list = malloc((n_nodes + 1) * sizeof(*list));
	if (!list) return 0;
	for (i = 0; i < n_nodes; i++) {
		if (!is_under(nodes[i]->path, p, false)) continue;
		list[n++] = nodes[i];
		total += PAK_ENTRY + pad4(rel_len(nodes[i], plen))
			+ pad4(nodes[i]->size);
	}
	qsort(list, n, sizeof(*list), by_path);

	blob = calloc(1, total);
	if (!blob) {
		free(list);
		return 0;
	}
	memcpy(blob, "PKAR", 4);
	put32(blob + 4, PAK_VERSION);
	put32(blob + 8, (uint32_t)n);
	put32(blob + 12, (uint32_t)total);
	off = PAK_HEADER;
	for (i = 0; i < n; i++) {
		const char *rel = list[i]->path + plen + (plen ? 1 : 0);
		size_t rlen = rel_len(list[i], plen);

		put16(blob + off, (uint32_t)rlen);
		put16(blob + off + 2, list[i]->dir ? PAK_FLAG_DIR : 0);
		put32(blob + off + 4, (uint32_t)list[i]->size);
		put32(blob + off + 8, 0);
		off += PAK_ENTRY;
		memcpy(blob + off, rel, rlen);
		off += pad4(rlen);
		if (list[i]->size) memcpy(blob + off, contents(list[i]), list[i]->size);
		off += pad4(list[i]->size);
	}
	free(list);
	*out = blob;
	return total;
}

/* ------------------------------------------------------------------ */
/* State */

void vfs_set_persistent(const char *prefix)
{
	persist_set = normalise(prefix, persist, sizeof(persist));
	dirty = false;
}

bool vfs_dirty(void)
{
	return dirty && persist_writers == 0;
}

void vfs_mark_clean(void)
{
	dirty = false;
}

size_t vfs_heap_bytes(void)
{
	return heap_bytes;
}

void vfs_reset(void)
{
	size_t i;

	cwd[0] = '\0';

	for (i = 0; i < n_nodes; i++) free_node(nodes[i]);
	free(nodes);
	nodes = NULL;
	n_nodes = cap_nodes = 0;
	memset(fds, 0, sizeof(fds));
	persist_set = dirty = false;
	persist_writers = 0;
	heap_bytes = 0;
}
