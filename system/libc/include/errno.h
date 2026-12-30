#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_ERRNO_H
#define KILONS_ERRNO_H
#ifdef __cplusplus
extern thread_local int errno;
#else
extern _Thread_local int errno;
#endif
/* The standard requires errno to be a macro, including when backed by TLS. */
#ifndef errno
#define errno errno
#endif
#define ECANCELED 125
#define EOWNERDEAD 130
#define ENOTRECOVERABLE 131
#define ENXIO 6
#define EIO 5
#define EDOM 33
#define EFBIG 27
#define ENFILE 23
#define ENOSPC 28
#define EPIPE 32
#define ENOMEM 12
#define ENOTTY 25
#define ENOSYS 38
#define EINTR 4
#define E2BIG 7
#define ENOEXEC 8
#define ENOTDIR 20
#define ENAMETOOLONG 36
#define EBADF 9
#define EFAULT 14
#define EEXIST 17
#define ESPIPE 29
#define ENOENT 2
#define ECHILD 10
#define EAGAIN 11
#define EINPROGRESS 115
#define EACCES 13
#define EBUSY 16
#define EDEADLK 35
#define ENOLCK 37
#define EINVAL 22
#define EOVERFLOW 75
#define ELOOP 40
#define EISDIR 21
#define ERANGE 34
#define EPERM 1
#define EROFS 30
#define EMFILE 24
#define ENOTSOCK 88
#define ENOPROTOOPT 92
#define EPROTONOSUPPORT 93
#define ESOCKTNOSUPPORT 94
#define EAFNOSUPPORT 97
#define EWOULDBLOCK EAGAIN
#define ENOTSUP 95
#define EOPNOTSUPP ENOTSUP
#define EXDEV 18
#define ENOTEMPTY 39
#define ESRCH 3
#define EILSEQ 84
#define EADDRINUSE 98
#define EADDRNOTAVAIL 99
#define ENETDOWN 100
#define ENETUNREACH 101
#define EHOSTUNREACH 113
#define ENOBUFS 105
#define EISCONN 106
#define ENOTCONN 107
#define ETIMEDOUT 110
#define ECONNREFUSED 111
#define EMSGSIZE 90
#define EDESTADDRREQ 89
#endif

#ifdef __cplusplus
}
#endif
