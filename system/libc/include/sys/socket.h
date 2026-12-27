#ifdef __cplusplus
extern "C" {
#endif
#ifndef KILONS_SYS_SOCKET_H
#define KILONS_SYS_SOCKET_H
#include <stddef.h>
#include <sys/types.h>
#include "bits/local_socket.h"
#include "bits/internet_socket.h"
#define AF_UNSPEC 0
typedef unsigned socklen_t;
typedef unsigned short sa_family_t;
struct sockaddr {sa_family_t sa_family; char sa_data[14];};
struct sockaddr_storage {sa_family_t ss_family; __attribute__((aligned(sizeof(long)))) char data[120];};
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
