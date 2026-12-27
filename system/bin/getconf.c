#include "common.h"
struct variable {const char *name;int key;};
static const struct variable system_vars[]={
    {"ARG_MAX",_SC_ARG_MAX},{"CHILD_MAX",_SC_CHILD_MAX},{"CLK_TCK",_SC_CLK_TCK},
    {"OPEN_MAX",_SC_OPEN_MAX},{"PAGESIZE",_SC_PAGESIZE},{"PAGE_SIZE",_SC_PAGESIZE},
    {"HOST_NAME_MAX",_SC_HOST_NAME_MAX},{"IOV_MAX",_SC_IOV_MAX},
    {"_POSIX_VERSION",_SC_VERSION},{"_POSIX_THREADS",_SC_THREADS},
    {"NGROUPS_MAX",_SC_NGROUPS_MAX},{"ATEXIT_MAX",_SC_ATEXIT_MAX},{NULL,0}
};
static const struct variable path_vars[]={
    {"LINK_MAX",_PC_LINK_MAX},{"NAME_MAX",_PC_NAME_MAX},{"PATH_MAX",_PC_PATH_MAX},
    {"PIPE_BUF",_PC_PIPE_BUF},{"_POSIX_CHOWN_RESTRICTED",_PC_CHOWN_RESTRICTED},
    {"_POSIX_NO_TRUNC",_PC_NO_TRUNC},{NULL,0}
};
int main(int argc,char **argv)
{
    if(argc==2 && !strcmp(argv[1],"PATH")) {
        char path[PATH_MAX];
        if(!confstr(_CS_PATH,path,sizeof path))return complain("PATH");
        puts(path);
        return finish_output();
    }
    if(argc==2 || argc==3)for(const struct variable *v=argc==2?system_vars:path_vars;v->name;v++) {
        if(strcmp(argv[1],v->name))continue;
        errno=0;
        long value=argc==2?sysconf(v->key):pathconf(argv[2],v->key);
        if(value<0 && errno)return complain(argv[1]);
        if(value<0)puts("undefined");
        else printf("%ld\n",value);
        return finish_output();
    }
    return usage("getconf variable [path]");
}
