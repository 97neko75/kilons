#include "common.h"
int main(int argc,char **argv)
{
    int c;
    while((c=getopt(argc,argv,"i"))!=-1) {
        if(c!='i')return usage("env [-i] [name=value ...] [utility [arg ...]]");
        environ=NULL;
    }
    while(optind<argc && strchr(argv[optind],'=')) {
        if(putenv(argv[optind++])<0)return complain("env");
    }
    if(optind<argc) {
        execvp(argv[optind],argv+optind);
        int status=errno==ENOENT?127:126;
        perror(argv[optind]);
        return status;
    }
    for(char **p=environ;p && *p;p++)if(puts(*p)<0)return complain("env");
    return finish_output();
}
