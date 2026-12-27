#include "common.h"
#include <signal.h>

static const struct {const char *name;int value;} signals[]={
#define SIGNAL(s) {#s,SIG##s}
    SIGNAL(HUP),SIGNAL(INT),SIGNAL(QUIT),SIGNAL(ILL),SIGNAL(TRAP),SIGNAL(ABRT),
    SIGNAL(BUS),SIGNAL(FPE),SIGNAL(KILL),SIGNAL(USR1),SIGNAL(SEGV),SIGNAL(USR2),
    SIGNAL(PIPE),SIGNAL(ALRM),SIGNAL(TERM),SIGNAL(CHLD),SIGNAL(CONT),SIGNAL(STOP),
    SIGNAL(TSTP),SIGNAL(TTIN),SIGNAL(TTOU),SIGNAL(URG),SIGNAL(XCPU),SIGNAL(XFSZ),
    SIGNAL(VTALRM),SIGNAL(PROF),SIGNAL(WINCH),SIGNAL(POLL),SIGNAL(SYS),{NULL,0}
#undef SIGNAL
};
static int signum(const char *s)
{
    unsigned long n;
    if(!number(s,10,&n) && n<=INT_MAX)return (int)n;
    for(int i=0;signals[i].name;i++) {
        size_t j=0;
        while(s[j] && toupper((unsigned char)s[j])==signals[i].name[j])j++;
        if(!s[j] && !signals[i].name[j])return signals[i].value;
    }
    return -1;
}
int main(int argc,char **argv)
{
    int i=1,signo=SIGTERM,failed=0;
    const char *spec="kill [-s signal | -signal] pid ... | kill -l [status]";
    if(argc>1 && !strcmp(argv[1],"-l")) {
        if(argc>3)return usage(spec);
        int n=argc==3?signum(argv[2]):0,found=0;
        if(n>128)n-=128;
        for(int j=0;signals[j].name;j++)if(argc==2 || n==signals[j].value) {
            if(found)putchar(' ');
            fputs(signals[j].name,stdout);found=1;
        }
        if(!found)return usage(spec);
        putchar('\n');return finish_output();
    }
    if(argc>1 && !strcmp(argv[1],"-s")) {
        if(argc<3)return usage(spec);
        signo=signum(argv[2]);i=3;
    } else if(argc>1 && argv[1][0]=='-' && strcmp(argv[1],"--")) {
        signo=signum(argv[1]+1);i++;
    }
    if(i<argc && !strcmp(argv[i],"--"))i++;
    if(i==argc || signo<0)return usage(spec);
    for(;i<argc;i++) {
        char *end;
        errno=0;
        long pid=strtol(argv[i],&end,10);
        if(errno || *end || end==argv[i] || pid<INT_MIN || pid>INT_MAX)return usage(spec);
        if(kill((pid_t)pid,signo)<0)failed=complain(argv[i]);
    }
    return failed;
}
