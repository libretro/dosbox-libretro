/* Switch / Switch 2: no local sockets; the type only */
#ifndef LIBRETRO_SWITCH_SYS_UN_H
#define LIBRETRO_SWITCH_SYS_UN_H
#include <sys/socket.h>
struct sockaddr_un {
    sa_family_t sun_family;
    char sun_path[108];
};
#ifndef AF_UNIX
#define AF_UNIX 1
#endif
#endif
