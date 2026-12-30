/* Launch applications from installed freedesktop desktop entries. */
#include "../kde/desktop_entry.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <sys/wait.h>

int main(int argc,char **argv) {
    const char *home=getenv("XDG_DATA_HOME"),*dirs=getenv("XDG_DATA_DIRS");
    const char *locale=getenv("LC_ALL");
    if(!locale || !*locale)locale=getenv("LC_MESSAGES");
    if(!locale || !*locale)locale=getenv("LANG");
    const char *desktop=getenv("XDG_CURRENT_DESKTOP");
    char user_home[KD_PATH];
    if(!home || !*home) {
        const char *h=getenv("HOME");
        if(h && *h=='/') {
            int n=snprintf(user_home,sizeof user_home,"%s/.local/share",h);
            if(n<0 || (size_t)n>=sizeof user_home)return 2;
            home=user_home;
        } else home=NULL;
    }
    if(argc<2) {fprintf(stderr,"usage: kstart --list | DESKTOP-ID [FILE ...]\n");return 2;}
    struct kd_catalog c={0};
    if(kd_catalog_load_all(&c,home,dirs,locale,desktop)<0){perror("kstart: catalog");return 1;}
    if(!strcmp(argv[1],"--list")) {
        for(size_t i=0;i<c.count;i++)printf("%s\t%s\n",c.entries[i].id,c.entries[i].name);
        kd_catalog_free(&c);return 0;
    }
    const struct kd_entry *entry=NULL;
    for(size_t i=0;i<c.count;i++)if(!strcmp(c.entries[i].id,argv[1])){entry=&c.entries[i];break;}
    struct kd_entry direct;
    if(!entry && argv[1][0]=='/' &&
       kd_entry_read(&direct,argv[1],argv[1],locale,desktop)==0 && kd_entry_available(&direct))
        entry=&direct;
    if(!entry){fprintf(stderr,"kstart: application not found: %s\n",argv[1]);kd_catalog_free(&c);return 1;}
    /* URI and path arguments retain their boundaries. */
    const char **files=calloc((size_t)argc,sizeof *files),**uris=calloc((size_t)argc,sizeof *uris);
    if(!files || !uris){free(files);free(uris);kd_catalog_free(&c);return 1;}
    size_t nf=0,nu=0;
    for(int i=2;i<argc;i++) {
        if(strstr(argv[i],"://") || !strncmp(argv[i],"file:",5))uris[nu++]=argv[i];
        else files[nf++]=argv[i];
    }
    int child=kd_entry_launch(entry,files,uris,"/bin/kgterm");
    free(files);free(uris);kd_catalog_free(&c);
    if(child<0){perror("kstart: launch");return 1;}
    int status;
    while(waitpid(child,&status,0)<0)if(errno!=EINTR)return 1;
    if(WIFEXITED(status))return WEXITSTATUS(status);
    return 1;
}
