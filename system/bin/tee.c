#include "common.h"
#include <signal.h>
int main(int argc,char **argv)
{
    int append=0,c,failed=0;
    while((c=getopt(argc,argv,"ai"))!=-1) {
        if(c=='a')append=1;
        else if(c=='i'){if(signal(SIGINT,SIG_IGN)==SIG_ERR)return complain("signal");}
        else return usage("tee [-ai] [file ...]");
    }
    int *out=calloc((size_t)argc,sizeof *out);
    if(!out)return complain("tee");
    for(int i=optind;i<argc;i++) {
        out[i]=open(argv[i],O_CREAT|O_WRONLY|(append?O_APPEND:O_TRUNC),0666);
        if(out[i]<0)failed=complain(argv[i]);
    }
    unsigned char buf[4096];
    int echo=1;
    for(;;) {
        ssize_t n=read(0,buf,sizeof buf);
        if(n<0 && errno==EINTR)continue;
        if(n<=0){if(n<0)failed=complain("stdin");break;}
        if(echo && send_bytes(1,buf,n)<0){failed=complain("stdout");echo=0;}
        for(int i=optind;i<argc;i++)if(out[i]>=0 && send_bytes(out[i],buf,n)<0) {
            failed=complain(argv[i]);close(out[i]);out[i]=-1;
        }
    }
    for(int i=optind;i<argc;i++)if(out[i]>=0 && close(out[i])<0)failed=complain(argv[i]);
    free(out);
    return failed;
}
