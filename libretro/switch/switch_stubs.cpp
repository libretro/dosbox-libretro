/* Switch, Switch 2 and Vita: what DOSBox-X calls and the C library there
 * lacks.
 * Weak, so a library that has one wins. */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>

#define WEAK __attribute__((weak))

struct passwd;

extern "C" {

WEAK char *dirname(char *path)
{
    static char dot[] = ".";
    char *slash = path ? strrchr(path, '/') : NULL;
    if (!slash)
        return dot;
    if (slash == path)
        slash++;
    *slash = '\0';
    return path;
}

WEAK int execlp(const char *, const char *, ...) { errno = ENOSYS; return -1; }
WEAK int flock(int, int) { return 0; }
WEAK int futimens(int, const struct timespec[2]) { return 0; }
WEAK struct passwd *getpwuid(uid_t) { return NULL; }
WEAK uid_t getuid(void) { return 0; }
WEAK FILE *popen(const char *, const char *) { errno = ENOSYS; return NULL; }
WEAK int pclose(FILE *) { return -1; }
WEAK int pthread_sigmask(int, const sigset_t *, sigset_t *) { return 0; }
WEAK ssize_t readlink(const char *, char *, size_t) { errno = EINVAL; return -1; } /* no symlinks */

} // extern "C"
