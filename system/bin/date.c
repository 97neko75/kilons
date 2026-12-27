#include "common.h"
#include <time.h>

int main(int argc,char **argv)
{
    int c;
    const char *spec="date [-u] [+format]";
    while((c=getopt(argc,argv,"u"))!=-1)if(c!='u')return usage(spec);
    if(argc-optind>1 || (argc>optind && *argv[optind]!='+'))return usage(spec);
    const char *format=optind<argc?argv[optind]+1:"%a %b %e %T %Z %Y";
    time_t now=time(NULL);
    struct tm date;
    if(now==(time_t)-1 || !gmtime_r(&now,&date))return complain("date");
    char output[4096]={0};
    if(*format && !strftime(output,sizeof output,format,&date)) {
        dprintf(2,"date: unsupported format or result too long\n");
        return 1;
    }
    puts(output);
    return finish_output();
}
