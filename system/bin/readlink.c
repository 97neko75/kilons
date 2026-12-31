#include "common.h"
#if defined(__linux__)
extern char *realpath(const char *restrict,char *restrict);
#endif
int main(int argc,char **argv)
{
    int canonical=0,no_newline=0,c,failed=0;
    while((c=getopt(argc,argv,"fn"))!=-1) {
        if(c=='f')canonical=1;else if(c=='n')no_newline=1;
        else return usage("readlink [-fn] path ...");
    }
    if(optind==argc || (no_newline && argc-optind!=1))return usage("readlink [-fn] path ...");
    for(int i=optind;i<argc;i++) {
        char out[PATH_MAX];ssize_t n;
        if(canonical) {
            if(!realpath(argv[i],out)){failed=complain(argv[i]);continue;}
            n=(ssize_t)strlen(out);
        } else {
            n=readlink(argv[i],out,sizeof out);
            if(n<0 || (size_t)n==sizeof out){if(n>=0)errno=ENAMETOOLONG;failed=complain(argv[i]);continue;}
        }
        if(fwrite(out,1,(size_t)n,stdout)!=(size_t)n || (!no_newline && putchar('\n')==EOF))failed=1;
    }
    return failed|finish_output();
}
