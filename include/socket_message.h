#ifndef KILONS_SOCKET_MESSAGE_H
#define KILONS_SOCKET_MESSAGE_H
#include <stddef.h>
#include <stdint.h>

/* AMD64 local socket message ABI. File references are passed with SCM_RIGHTS. */
#define KILONS_SYS_SENDMSG 46
#define KILONS_SYS_RECVMSG 47
#define KILONS_MSG_CTRUNC 8
#define KILONS_MSG_CMSG_CLOEXEC 0x40000000
#define KILONS_SCM_RIGHTS 1
#define KILONS_RIGHTS_MAX 8
struct kilons_iovec { uint64_t base, length; };
struct kilons_msghdr {
    uint64_t name;
    uint32_t namelen, pad;
    uint64_t iov, iovlen, control, controllen;
    int32_t flags;
    uint32_t pad2;
};
struct kilons_cmsghdr { uint64_t length; int32_t level, type; };
_Static_assert(sizeof(struct kilons_msghdr)==56,"socket message ABI");
_Static_assert(sizeof(struct kilons_cmsghdr)==16,"control message ABI");
#endif
