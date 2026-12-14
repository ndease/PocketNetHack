/*
 * vfs-redirect.h - force-included (-include) into the NetHack sources that
 * touch files (see NH_VFS_SRCS in the Makefile).
 *
 * Pulls in the system headers those files use first, so their include
 * guards keep them from being re-read under the macros below, then renames
 * every file-system call onto the RAM file system in vfs.h. The stdio
 * calls on an open FILE (fread, fseek, fclose...) need no renaming:
 * vfs_fopen returns a real FILE backed by vfs callbacks.
 */
#ifndef POCKET_VFS_REDIRECT_H
#define POCKET_VFS_REDIRECT_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <dirent.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>

#include "vfs.h"

#define fopen    vfs_fopen
#define fdopen   vfs_fdopen
#define open     vfs_open
#define creat    vfs_creat
#define read     vfs_read
#define write    vfs_write
#define lseek    vfs_lseek
#define close    vfs_close
#define stat     vfs_stat       /* both struct stat and stat() */
#define remove   vfs_remove
#define unlink   vfs_unlink
#define rename   vfs_rename
#define access   vfs_access
#define chmod    vfs_chmod
#define mkdir    vfs_mkdir
#define chdir    vfs_chdir
#define fcntl    vfs_fcntl      /* file locks (record, logfile) */
#define DIR      VFS_DIR
#define dirent   vfs_dirent     /* struct dirent */
#define opendir  vfs_opendir
#define readdir  vfs_readdir
#define closedir vfs_closedir

#endif
