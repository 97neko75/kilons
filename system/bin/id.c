#include "common.h"
int main(int argc,char **argv)
{
    int mode=0,real=0,c;
    const char *spec="id [-G | -g [-r] | -u [-r]]";
    while((c=getopt(argc,argv,"Ggur"))!=-1) {
        if(c=='r')real=1;
        else if(c=='?' || (mode && mode!=c))return usage(spec);
        else mode=c;
    }
    if(optind!=argc || (real && (!mode || mode=='G')))return usage(spec);
    if(mode=='u')printf("%u\n",real?getuid():geteuid());
    else if(mode=='g')printf("%u\n",real?getgid():getegid());
    else if(mode=='G') {
        printf("%u",getgid());
        if(getegid()!=getgid())printf(" %u",getegid());
        putchar('\n');
    } else {
        printf("uid=%u gid=%u",getuid(),getgid());
        if(getuid()!=geteuid())printf(" euid=%u",geteuid());
        if(getgid()!=getegid())printf(" egid=%u",getegid());
        putchar('\n');
    }
    return finish_output();
}
