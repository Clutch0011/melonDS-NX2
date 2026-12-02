/* Horizon has no Unix-domain sockets, so libounce has no <sys/un.h>.
   libslirp names struct sockaddr_un only on paths melonDS never takes
   (forwarding to a Unix socket); this lets it compile. The layout is
   FreeBSD's, like libounce's struct sockaddr. */
#ifndef SWITCH2_COMPAT_SYS_UN_H
#define SWITCH2_COMPAT_SYS_UN_H

#include <sys/socket.h>

struct sockaddr_un {
    unsigned char sun_len;
    sa_family_t sun_family; /* AF_UNIX */
    char sun_path[104];
};

#endif
