#include <errno.h>
#include <limits.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/resource.h>
#include <sys/utsname.h>
#include <unistd.h>
#include "bits/terminal.h"
#include "syscall_internal.h"

long sysconf(int name)
{
    switch(name) {
    case _SC_ARG_MAX:return ARG_MAX;
    /* The kernel grows its process table until memory is exhausted. POSIX
     * permits -1 with errno unchanged when the limit is indeterminate. */
    case _SC_CHILD_MAX:return -1;
    case _SC_CLK_TCK:return 100;
    case _SC_OPEN_MAX: { struct rlimit limit; return getrlimit(RLIMIT_NOFILE,&limit)<0?-1:(long)limit.rlim_cur; }
    case _SC_PAGESIZE:return 4096;
    case _SC_HOST_NAME_MAX:return KILONS_UTS_SIZE-1;
    case _SC_IOV_MAX:return IOV_MAX;
    case _SC_SAVED_IDS:return 1;
    case _SC_NGROUPS_MAX:return 0;
    case _SC_ATEXIT_MAX:return 32;
    /* These revisions or facilities are not claimed as supported. */
    case _SC_VERSION:case _SC_THREADS:case _SC_THREAD_THREADS_MAX:
    case _SC_JOB_CONTROL:case _SC_MAPPED_FILES:case _SC_MONOTONIC_CLOCK:return -1;
    default:errno=EINVAL;return -1;
    }
}

static long path_limit(int name)
{
    switch(name) {
    case _PC_LINK_MAX:return 8; /* portable minimum */
    case _PC_NAME_MAX:return NAME_MAX;
    case _PC_PATH_MAX:return PATH_MAX;
    case _PC_PIPE_BUF:return PIPE_BUF;
    case _PC_CHOWN_RESTRICTED:case _PC_NO_TRUNC:return 1;
    case _PC_MAX_CANON:return KILONS_MAX_CANON;
    case _PC_MAX_INPUT:case _PC_VDISABLE:return -1;
    default:errno=EINVAL;return -1;
    }
}

long pathconf(const char *path,int name)
{
    struct stat info;
    if(stat(path,&info)<0)return -1;
    return path_limit(name);
}

long fpathconf(int fd,int name)
{
    struct stat info;
    if(fstat(fd,&info)<0)return -1;
    return path_limit(name);
}

size_t confstr(int name,char *buffer,size_t size)
{
    static const char path[]="/bin";
    if(name!=_CS_PATH){errno=EINVAL;return 0;}
    if(size) {
        size_t copied=size-1<sizeof path-1?size-1:sizeof path-1;
        memcpy(buffer,path,copied);
        buffer[copied]=0;
    }
    return sizeof path;
}

int uname(struct utsname *result)
{
    return (int)k_posix_result(k_syscall3(63,(long)result,0,0));
}

int gethostname(char *name,size_t length)
{
    struct utsname id;
    if(uname(&id)<0)return -1;
    size_t n=strlen(id.nodename)+1;
    if(n>length){errno=ENAMETOOLONG;return -1;}
    memcpy(name,id.nodename,n);
    return 0;
}

int getgroups(int count,gid_t groups[])
{
    return (int)k_posix_result(k_syscall3(115,count,(long)groups,0));
}
