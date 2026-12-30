#define _POSIX_C_SOURCE 200809L
#include "../system/kde/desktop_entry.h"
#include <assert.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/wait.h>
static void write_file(const char *path,const char *s) {
    FILE *f=fopen(path,"w");assert(f);assert(fputs(s,f)>=0);assert(fclose(f)==0);
}
int main(void) {
    char tmp[]="/tmp/kilons-kde-XXXXXX";assert(mkdtemp(tmp));
    char home[512],sys[512],a[512],b[512],path[512];
    snprintf(home,sizeof home,"%s/home",tmp);snprintf(sys,sizeof sys,"%s/sys",tmp);
    assert(!mkdir(home,0700) && !mkdir(sys,0700));
    snprintf(a,sizeof a,"%s/home/applications",tmp);snprintf(b,sizeof b,"%s/sys/applications",tmp);
    assert(!mkdir(a,0700) && !mkdir(b,0700));
    snprintf(path,sizeof path,"%s/home/applications/demo.desktop",tmp);
    write_file(path,"[Desktop Entry]\nType=Application\nName=Demo\nName[zh_CN]=演示\n"
        "Exec=/bin/echo \"hello world\" %c %i %F %%\nIcon=demo\nOnlyShowIn=KDE;\n");
    struct kd_entry e;assert(!kd_entry_read(&e,path,"demo.desktop","zh_CN.UTF-8","KDE"));
    assert(!strcmp(e.name,"演示") && kd_entry_available(&e));
    const char *files[]={"a b",";touch /tmp/no",NULL};
    struct kd_argv args;assert(!kd_entry_argv(&e,files,NULL,&args));
    assert(args.count==8 && !strcmp(args.v[1],"hello world") && !strcmp(args.v[2],"演示"));
    assert(!strcmp(args.v[3],"--icon") && !strcmp(args.v[5],"a b") &&
           !strcmp(args.v[6],";touch /tmp/no") && !strcmp(args.v[7],"%"));
    strcpy(e.exec,"/bin/echo %Z");assert(kd_entry_argv(&e,NULL,NULL,&args)<0);
    strcpy(e.exec,"/bin/echo \"unterminated");assert(kd_entry_argv(&e,NULL,NULL,&args)<0);
    strcpy(e.exec,"/bin/echo ;bad");assert(kd_entry_argv(&e,NULL,NULL,&args)<0);
    snprintf(path,sizeof path,"%s/home/applications/hidden.desktop",tmp);
    write_file(path,"[Desktop Entry]\nHidden=true\n");
    snprintf(path,sizeof path,"%s/sys/applications/hidden.desktop",tmp);
    write_file(path,"[Desktop Entry]\nType=Application\nName=Hidden\nExec=/bin/true\n");
    snprintf(path,sizeof path,"%s/sys/applications/other.desktop",tmp);
    write_file(path,"[Desktop Entry]\nType=Application\nName=Other\nExec=/bin/true\nNotShowIn=GNOME;\n");
    struct kd_catalog catalog={0};assert(!kd_catalog_load(&catalog,home,sys,"C","KDE"));
    assert(catalog.count==2);kd_catalog_free(&catalog);
    assert(!kd_catalog_load(&catalog,home,sys,"C","GNOME"));assert(catalog.count==0);
    kd_catalog_free(&catalog);
    assert(!kd_entry_read(&e,path,"other.desktop","C","KDE"));
    int child=kd_entry_launch(&e,NULL,NULL,NULL),status;assert(child>0 && waitpid(child,&status,0)==child);
    assert(WIFEXITED(status) && WEXITSTATUS(status)==0);
    snprintf(path,sizeof path,"%s/home/applications/demo.desktop",tmp);unlink(path);
    snprintf(path,sizeof path,"%s/home/applications/hidden.desktop",tmp);unlink(path);
    snprintf(path,sizeof path,"%s/sys/applications/hidden.desktop",tmp);unlink(path);
    snprintf(path,sizeof path,"%s/sys/applications/other.desktop",tmp);unlink(path);
    rmdir(a);rmdir(b);rmdir(home);rmdir(sys);rmdir(tmp);
    puts("Desktop Entry localization, precedence, Exec argv and launch PASS");return 0;
}
