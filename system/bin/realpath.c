#include "common.h"
#if defined(__linux__)
extern char *realpath(const char *restrict,char *restrict);
#endif
int main(int argc,char **argv)
{
    int c,quiet=0,failed=0;
    while((c=getopt(argc,argv,"q"))!=-1) {
        if(c!='q')return usage("realpath [-q] path ...");
        quiet=1;
    }
    if(optind==argc)return usage("realpath [-q] path ...");
    for(int i=optind;i<argc;i++) {
        char path[PATH_MAX];
        if(!realpath(argv[i],path)){if(!quiet)complain(argv[i]);failed=1;continue;}
        if(puts(path)<0)failed=1;
    }
    return failed|finish_output();
}
