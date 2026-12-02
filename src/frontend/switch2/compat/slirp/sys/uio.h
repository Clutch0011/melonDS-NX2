/* libounce has struct iovec (for sendmsg) but no <sys/uio.h>; libslirp
   includes it for the struct only. For libslirp's build alone (see
   CMakeLists.txt). */
#ifndef SWITCH2_COMPAT_SYS_UIO_H
#define SWITCH2_COMPAT_SYS_UIO_H

#include <sys/_iovec.h>

#endif
