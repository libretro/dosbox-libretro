/* Files through the frontend's VFS (RetroArch on Android hands out saf://
 * paths no C library can open). Only paths with a scheme ("saf://...") go
 * through it; every other path is the C library's, as before. */
#ifndef LIBRETRO_VFS_H
#define LIBRETRO_VFS_H

#include <stdio.h>
#include <sys/types.h>
#include <sys/stat.h>

#ifdef __cplusplus
extern "C" {
#endif

/* retro_set_environment: asks the frontend for its VFS */
void lrvfs_init(void *environ_cb);
/* a path of the frontend's VFS ("scheme://...", and the VFS is there) */
int lrvfs_is(const char *path);

/* the C library's for other paths */
FILE *lrvfs_fopen_any(const char *path, const char *mode);
int lrvfs_stat_any(const char *path, struct stat *st);
int lrvfs_access_any(const char *path, int mode);
int lrvfs_unlink_any(const char *path);
int lrvfs_mkdir_any(const char *path, mode_t mode);
int lrvfs_rmdir_any(const char *path);
int lrvfs_rename_any(const char *from, const char *to);

/* a directory of the VFS: names one by one, NULL at the end */
void *lrvfs_opendir(const char *path);
const char *lrvfs_readdir(void *dir, int *is_dir);
void lrvfs_closedir(void *dir);

#ifdef __cplusplus
}

#include <istream>
/* An input stream on the file: the frontend's VFS for its paths, an
 * ifstream for others; nullptr when it could not be opened (CD images and
 * cue sheets are read through C++ streams) */
std::istream *lrvfs_istream(const char *path, bool binary);
#endif

#endif
