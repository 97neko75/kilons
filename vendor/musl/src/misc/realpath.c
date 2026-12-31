/* kilons port: resolve atomically in the VFS, which owns mount and symlink
 * traversal. The upstream implementation remains in musl release 1.2.5. */
#include <stdlib.h>
#include <limits.h>
#include <errno.h>
#include <string.h>
#include "syscall.h"

char *realpath(const char *restrict path,char *restrict resolved)
{
    if(!path){errno=EINVAL;return 0;}
    char buffer[PATH_MAX];
    if(__syscall_ret(__syscall(512,path,buffer,sizeof buffer))<0)return 0;
    return resolved?strcpy(resolved,buffer):strdup(buffer);
}
