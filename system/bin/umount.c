#include "admin.h"
int main(int argc,char **argv)
{
    int failed=0;if(argc<2)return usage("umount directory ...");
    for(int i=1;i<argc;i++)if(admin_call(KILONS_SYS_UMOUNT,(long)argv[i],0,0)<0)failed|=complain(argv[i]);
    return failed;
}
