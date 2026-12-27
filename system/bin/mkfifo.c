#include "common.h"

int main(int argc,char **argv)
{
    unsigned long mode=0666;
    int c,exact=0,failed=0;
    const char *spec="mkfifo [-m octal] name ...";
    while((c=getopt(argc,argv,"m:"))!=-1) {
        if(c!='m' || number(optarg,8,&mode)<0 || mode>07777)return usage(spec);
        exact=1;
    }
    if(optind==argc)return usage(spec);
    if(exact)umask(0);
    for(int i=optind;i<argc;i++)
        if(mkfifo(argv[i],(mode_t)mode)<0)failed=complain(argv[i]);
    return failed;
}
