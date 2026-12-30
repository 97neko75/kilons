#include "common.h"
int main(int argc,char **argv) {
    int quiet=0;
    int c;
    while((c=getopt(argc,argv,"s"))!=-1) {
        if(c=='s')quiet=1;
        else return usage("tty [-s]");
    }
    if(optind!=argc)return usage("tty [-s]");
    char name[64];
    int rc=ttyname_r(0,name,sizeof name);
    if(rc) {
        if(!quiet && (puts("not a tty")<0 || fflush(stdout)<0))return 1;
        return 1;
    }
    if(!quiet && (puts(name)<0 || finish_output()))return 1;
    return 0;
}
