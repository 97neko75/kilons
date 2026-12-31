#include "common.h"
extern char **environ;
int main(int argc,char **argv)
{
    int zero=0,c,missing=0;
    while((c=getopt(argc,argv,"0"))!=-1) {
        if(c!='0')return usage("printenv [-0] [name ...]");
        zero=1;
    }
    if(optind==argc) {
        for(char **p=environ;*p;p++)if(fputs(*p,stdout)<0 || putchar(zero?0:'\n')==EOF)return 1;
    } else for(int i=optind;i<argc;i++) {
        const char *s=getenv(argv[i]);
        if(!s){missing=1;continue;}
        if(fputs(s,stdout)<0 || putchar(zero?0:'\n')==EOF)return 1;
    }
    return missing|finish_output();
}
