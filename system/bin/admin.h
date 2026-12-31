#ifndef KILONS_ADMIN_H
#define KILONS_ADMIN_H
#include "common.h"
#include "../../include/core_admin.h"
#include <syscall_internal.h>
static inline long admin_call(long nr,long a,long b,long c)
{return k_posix_result(k_syscall3(nr,a,b,c));}
#endif
