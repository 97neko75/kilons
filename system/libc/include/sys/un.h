#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SYS_UN_H
#define KILONS_SYS_UN_H
#include <sys/socket.h>
struct sockaddr_un { sa_family_t sun_family; char sun_path[KILONS_UNIX_PATH_MAX]; };
#endif

#ifdef __cplusplus
}
#endif
