#include <sys/resource.h>
#include <errno.h>
#include "bits/resource_abi.h"
#include "syscall_internal.h"

static int native_resource(int resource)
{
    if (resource==RLIMIT_NOFILE) return KILONS_RLIMIT_NOFILE;
    if (resource==RLIMIT_FSIZE) return KILONS_RLIMIT_FSIZE;
    errno=EINVAL;
    return -1;
}
int getrlimit(int resource,struct rlimit *limit)
{
    int n=native_resource(resource);
    if(n<0)return -1;
    return (int)k_posix_result(k_syscall3(KILONS_SYS_GETRLIMIT,n,(long)limit,0));
}
int setrlimit(int resource,const struct rlimit *limit)
{
    int n=native_resource(resource);
    if(n<0)return -1;
    return (int)k_posix_result(k_syscall3(KILONS_SYS_SETRLIMIT,n,(long)limit,0));
}
