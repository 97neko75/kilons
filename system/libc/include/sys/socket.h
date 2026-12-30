#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SYS_SOCKET_H
#define KILONS_SYS_SOCKET_H
#include <stddef.h>
#include <sys/types.h>
#include <sys/uio.h>
#include "bits/local_socket.h"
#include "bits/internet_socket.h"
#define AF_UNSPEC 0
struct ucred { int pid; unsigned uid,gid; };
typedef unsigned socklen_t;
typedef unsigned short sa_family_t;
struct sockaddr {sa_family_t sa_family; char sa_data[14];};
struct sockaddr_storage {sa_family_t ss_family; char data[126];} __attribute__((aligned(sizeof(long))));
struct msghdr {
    void *msg_name;
    socklen_t msg_namelen;
    struct iovec *msg_iov;
    size_t msg_iovlen;
    void *msg_control;
    size_t msg_controllen;
    int msg_flags;
};
struct cmsghdr { size_t cmsg_len; int cmsg_level,cmsg_type; };
#define SCM_RIGHTS 1
#define MSG_CTRUNC 8
#define MSG_TRUNC 32
#define MSG_CMSG_CLOEXEC 0x40000000
#define CMSG_ALIGN(n) (((n)+sizeof(size_t)-1)&~(sizeof(size_t)-1))
#define CMSG_LEN(n) (CMSG_ALIGN(sizeof(struct cmsghdr))+(n))
#define CMSG_SPACE(n) (CMSG_ALIGN(sizeof(struct cmsghdr))+CMSG_ALIGN(n))
#define CMSG_DATA(c) ((unsigned char *)(c)+CMSG_ALIGN(sizeof(struct cmsghdr)))
#define CMSG_FIRSTHDR(m) ((m)->msg_control && (m)->msg_controllen>=sizeof(struct cmsghdr) ? (struct cmsghdr *)(m)->msg_control : (struct cmsghdr *)0)
static inline struct cmsghdr *kilons_cmsg_nxthdr(const struct msghdr *m,const struct cmsghdr *c) {
    if(!m || !c || !m->msg_control || c->cmsg_len<sizeof(*c) ||
       c->cmsg_len>m->msg_controllen) return (struct cmsghdr *)0;
    size_t pos=(size_t)((const unsigned char *)c-(const unsigned char *)m->msg_control);
    size_t step=CMSG_ALIGN(c->cmsg_len);
    if(pos>m->msg_controllen || step>m->msg_controllen-pos ||
       sizeof(*c)>m->msg_controllen-pos-step)return (struct cmsghdr *)0;
    return (struct cmsghdr *)((unsigned char *)m->msg_control+pos+step);
}
#define CMSG_NXTHDR(m,c) kilons_cmsg_nxthdr((m),(c))
ssize_t sendmsg(int,const struct msghdr *,int);
ssize_t recvmsg(int,struct msghdr *,int);
int socket(int,int,int);
int bind(int,const struct sockaddr *,socklen_t);
int listen(int,int);
int connect(int,const struct sockaddr *,socklen_t);
int accept(int,struct sockaddr *__restrict,socklen_t *__restrict);
int accept4(int,struct sockaddr *__restrict,socklen_t *__restrict,int);
int getsockname(int,struct sockaddr *__restrict,socklen_t *__restrict);
int getpeername(int,struct sockaddr *__restrict,socklen_t *__restrict);
int socketpair(int,int,int,int [2]);
int shutdown(int,int);
ssize_t send(int,const void *,size_t,int);
ssize_t recv(int,void *,size_t,int);
ssize_t sendto(int,const void *,size_t,int,const struct sockaddr *,socklen_t);
ssize_t recvfrom(int,void *__restrict,size_t,int,struct sockaddr *__restrict,socklen_t *__restrict);
int getsockopt(int,int,int,void *__restrict,socklen_t *__restrict);
#endif

#ifdef __cplusplus
}
#endif
