/* iOS and tvOS: system() is unavailable there; DOSBox-X uses it only to run
 * a host command for printed or captured output, which these cannot do. */
#ifndef LIBRETRO_IOS_NO_SYSTEM_H
#define LIBRETRO_IOS_NO_SYSTEM_H
#include <stdlib.h>
static inline int dbx_no_system(const char *cmd) { (void)cmd; return -1; }
#define system(cmd) dbx_no_system(cmd)
#endif
