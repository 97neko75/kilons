#include "common.h"

static int copy_file(const char *source,const char *dest,int force)
{
    struct stat from,to;
    int input=open(source,O_RDONLY);
    if(input<0)return complain(source);
    int failed=0;
    if(fstat(input,&from)<0)failed=complain(source);
    else if(!S_ISREG(from.st_mode)) {
        dprintf(2,"cp: %s: expected a regular file\n",source);
        failed=1;
    }
    if(failed){close(input);return 1;}
    int out=open(dest,O_WRONLY|O_CREAT,from.st_mode&0777);
    if(out<0 && force && errno==EACCES) {
        if(stat(dest,&to)<0){failed=complain(dest);close(input);return failed;}
        if(from.st_dev==to.st_dev && from.st_ino==to.st_ino) {
            dprintf(2,"cp: %s and %s are the same file\n",source,dest);
            close(input);return 1;
        }
        if(!unlink(dest))out=open(dest,O_WRONLY|O_CREAT|O_EXCL,from.st_mode&0777);
    }
    if(out<0){failed=complain(dest);close(input);return failed;}
    /* Never truncate until both open descriptions have been compared. */
    if(fstat(out,&to)<0)failed=complain(dest);
    else if(from.st_dev==to.st_dev && from.st_ino==to.st_ino) {
        dprintf(2,"cp: %s and %s are the same file\n",source,dest);
        failed=1;
    } else if(ftruncate(out,0)<0)failed=complain(dest);
    char buf[4096];
    while(!failed) {
        ssize_t n=read(input,buf,sizeof buf);
        if(n<0 && errno==EINTR)continue;
        if(n<=0){if(n<0)failed=complain(source);break;}
        if(send_bytes(out,buf,(size_t)n)<0)failed=complain(dest);
    }
    if(close(input)<0)failed=complain(source);
    if(close(out)<0)failed=complain(dest);
    return failed;
}

int main(int argc,char **argv)
{
    int force=0,c,failed=0;
    const char *spec="cp [-f] source ... destination";
    while((c=getopt(argc,argv,"f"))!=-1) {
        if(c!='f')return usage(spec);
        force=1;
    }
    if(argc-optind<2)return usage(spec);
    const char *target=argv[argc-1];
    struct stat st;
    int dir=!stat(target,&st) && S_ISDIR(st.st_mode);
    if(!dir && argc-optind>2){errno=ENOTDIR;return complain(target);}
    for(int i=optind;i<argc-1;i++) {
        char path[PATH_MAX];
        const char *to=destination(target,dir,argv[i],path);
        failed|=to?copy_file(argv[i],to,force):complain(target);
    }
    return failed;
}
