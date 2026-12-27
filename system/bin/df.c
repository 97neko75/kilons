#include "common.h"
#include <sys/statvfs.h>

/* Report space for each supplied path. With no operands, report /. */
int main(int argc,char **argv)
{
    int c,failed=0;
    while((c=getopt(argc,argv,"Pk"))!=-1)
        if(c!='P' && c!='k')return usage("df [-Pk] [path ...]");
    printf("Filesystem  1024-blocks  Used  Available  Capacity\n");
    int count=argc-optind;
    for(int i=0;i<(count?count:1);i++){
        const char *path=count?argv[optind+i]:"/";
        struct statvfs s;
        if(statvfs(path,&s)<0){failed=complain(path);continue;}
        unsigned long scale=s.f_frsize?s.f_frsize:s.f_bsize;
        if(!scale || (s.f_blocks && scale>~0UL/s.f_blocks) ||
           s.f_bfree>s.f_blocks || s.f_bavail>s.f_bfree){
            errno=EOVERFLOW;failed=complain(path);continue;
        }
        unsigned long total=s.f_blocks*scale/1024;
        unsigned long used=(s.f_blocks-s.f_bfree)*scale/1024;
        unsigned long avail=s.f_bavail*scale/1024;
        unsigned long divisor=used+avail;
        unsigned long percent=divisor?(used*100+divisor-1)/divisor:0;
        printf("%s  %lu  %lu  %lu  %lu%%\n",path,total,used,avail,percent);
    }
    return failed|finish_output();
}
