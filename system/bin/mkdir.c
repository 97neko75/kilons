#include "common.h"

static int ensure(char *path,unsigned mode,int existing)
{
    if(!mkdir(path,mode))return 0;
    if(existing && errno==EEXIST) {
        struct stat st;
        if(stat(path,&st)<0)return -1;
        if(S_ISDIR(st.st_mode))return 0;
        errno=ENOTDIR;
    }
    return -1;
}

int main(int argc,char **argv)
{
    int parents=0,failed=0,c;
    unsigned long mode=0777;
    const char *spec="mkdir [-p] [-m octal] directory ...";
    int custom=0;
    while((c=getopt(argc,argv,"pm:"))!=-1) {
        if(c=='p')parents=1;
        else if(c=='m' && !number(optarg,8,&mode) && mode<=07777)custom=1;
        else return usage(spec);
    }
    if(optind==argc)return usage(spec);
    unsigned mask=umask(0);
    for(int i=optind;i<argc;i++) {
        char *s=argv[i];
        size_t n=strlen(s);
        while(n>1 && s[n-1]=='/')s[--n]=0;
        int bad=0;
        if(parents && *s)for(char *p=s+1;*p;p++) {
            if(*p!='/' || p[-1]=='/')continue;
            *p=0;
            if(ensure(s,(0777&~mask)|0300,1)<0){failed=complain(s);bad=1;}
            *p='/';
            if(bad)break;
        }
        if(!bad && ensure(s,custom?mode:mode&~mask,parents)<0)failed=complain(s);
    }
    umask(mask);
    return failed;
}
