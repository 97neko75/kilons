#include <sys/resource.h>
#include "bits/resource_abi.h"
#include "syscall_internal.h"

int getrlimit(int resource,struct rlimit *limit)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_GETRLIMIT,resource,(long)limit,0));
}
int setrlimit(int resource,const struct rlimit *limit)
{
    return (int)k_posix_result(k_syscall3(KILONS_SYS_SETRLIMIT,resource,(long)limit,0));
}
