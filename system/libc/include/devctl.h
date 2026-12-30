#ifndef KILONS_DEVCTL_H
#define KILONS_DEVCTL_H
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif
int posix_devctl(int,int,void *__restrict,size_t,int *__restrict);
#ifdef __cplusplus
}
#endif
#endif
