#ifndef KILONS_LOCAL_SOCKET_H
#define KILONS_LOCAL_SOCKET_H

#define AF_UNSPEC 0
#define AF_UNIX 1
#define AF_LOCAL AF_UNIX
#define PF_UNIX AF_UNIX
#define PF_LOCAL AF_LOCAL
#define SOCK_STREAM 1
#define SOCK_NONBLOCK 04000
#define SOCK_CLOEXEC 02000000
#define SOCK_CLOFORK 04000000
#define SHUT_RD 0
#define SHUT_WR 1
#define SHUT_RDWR 2
#define MSG_PEEK 2
#define MSG_DONTWAIT 64
#define MSG_NOSIGNAL 16384
#define SOL_SOCKET 1
#define SO_TYPE 3
#define SO_ERROR 4
#define SO_SNDBUF 7
#define SO_RCVBUF 8
#define SO_PEERCRED 17
/* Credentials captured when a local stream connection is established. */
struct kilons_ucred { int pid; unsigned uid,gid; };
#define KILONS_SYS_SOCKET 41
#define KILONS_SYS_CONNECT 42
#define KILONS_SYS_ACCEPT 43
#define KILONS_SYS_BIND 49
#define KILONS_SYS_LISTEN 50
#define KILONS_SYS_GETSOCKNAME 51
#define KILONS_SYS_GETPEERNAME 52
#define KILONS_SYS_ACCEPT4 288
#define KILONS_SYS_SOCKETPAIR 53
#define KILONS_UNIX_PATH_MAX 108
#define KILONS_LISTEN_MAX 16
#define KILONS_SYS_SHUTDOWN 48
#define KILONS_SYS_SEND 44
#define KILONS_SYS_RECV 45
#define KILONS_SYS_GETSOCKOPT 55

#endif
