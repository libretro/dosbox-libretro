/* Included after a source's own includes: its file calls go through
 * libretro_vfs.h (only paths of the frontend's VFS change) */
#ifndef LIBRETRO_VFS_REDIRECT_H
#define LIBRETRO_VFS_REDIRECT_H
#if defined(__LIBRETRO__)
#include "libretro_vfs.h"
#endif
#if defined(__LIBRETRO__) && !defined(_WIN32) /* Windows: no VFS-only paths */
#undef fopen
#undef fopen64
#define fopen(p, m) lrvfs_fopen_any(p, m)
#define fopen64(p, m) lrvfs_fopen_any(p, m)
#define stat(p, b) lrvfs_stat_any(p, b)
#define access(p, m) lrvfs_access_any(p, m)
#define unlink(p) lrvfs_unlink_any(p)
#define mkdir(p, m) lrvfs_mkdir_any(p, m)
#define rmdir(p) lrvfs_rmdir_any(p)
#define rename(a, b) lrvfs_rename_any(a, b)
#endif
#endif
