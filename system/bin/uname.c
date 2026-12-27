#include "common.h"
#include <sys/utsname.h>

int main(int argc,char **argv)
{
    unsigned selected=0;
    int c;
    const char *options="snrvm";
    while((c=getopt(argc,argv,"asnrvm"))!=-1) {
        if(c=='a')selected=31;
        else if(c=='?')return usage("uname [-amnrsv]");
        else selected|=1u<<(strchr(options,c)-options);
    }
    if(optind!=argc)return usage("uname [-amnrsv]");
    struct utsname u;
    if(uname(&u)<0)return complain("uname");
    const char *values[]={u.sysname,u.nodename,u.release,u.version,u.machine};
    if(!selected)selected=1;
    int space=0;
    for(unsigned i=0;i<5;i++)if(selected&(1u<<i)) {
        if(space)putchar(' ');
        fputs(values[i],stdout);
        space=1;
    }
    putchar('\n');
    return finish_output();
}
