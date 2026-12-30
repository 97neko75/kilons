#include "../system/kde/application_activation.h"
#include "../system/kde/desktop_entry.h"
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/wait.h>
int main(int argc,char **argv) {
    if(argc==4 && !strcmp(argv[1],"--launch")) {
        struct kd_entry entry;
        if(kd_entry_read(&entry,argv[2],argv[3],"C","KDE")<0)return 2;
        int child=kd_entry_launch(&entry,NULL,NULL,NULL),status;
        if(child<0)return 1;
        while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 1;
        return WIFEXITED(status)?WEXITSTATUS(status):1;
    }
    if(argc<2 || argc>4)return 2;
    const char *files[2]={argc>2?argv[2]:NULL,NULL};
    const char *uris[2]={argc>3?argv[3]:NULL,NULL};
    return kd_dbus_activate(argv[1],files,uris)==0?0:1;
}
