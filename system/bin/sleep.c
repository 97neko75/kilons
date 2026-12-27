#include "common.h"
#include <time.h>
int main(int argc,char **argv)
{
    unsigned long seconds;
    if(argc!=2 || number(argv[1],10,&seconds) || seconds>LONG_MAX)return usage("sleep seconds");
    struct timespec ts={(long)seconds,0};
    while(nanosleep(&ts,&ts)<0)if(errno!=EINTR)return complain("sleep");
    return 0;
}
