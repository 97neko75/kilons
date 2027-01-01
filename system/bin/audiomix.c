#include "../audio/service.h"
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
int main(int argc,char **argv) {
    const char *path=KA_SOCKET;int i=1;
    if(i+1<argc && !strcmp(argv[i],"-s")){path=argv[i+1];i+=2;}
    unsigned op=KA_STATUS,value=0;
    if(i<argc) {
        if(i+2!=argc || strcmp(argv[i],"volume"))goto usage;
        char *end;unsigned long v=strtoul(argv[i+1],&end,10);
        if(!*argv[i+1] || *end || v>KA_GAIN_MAX)goto usage;
        op=KA_MASTER;value=(unsigned)v;
    }
    signal(SIGPIPE,SIG_IGN);
    uint32_t status=0;int fd=ka_connect(path,op,value,&status);
    if(fd<0){perror("audiomix");return 1;}
    close(fd);printf("master %u%%, active streams %u\n",status&65535U,status>>16);return 0;
usage:
    fprintf(stderr,"usage: audiomix [-s SOCKET] [volume 0..200]\n");return 2;
}
