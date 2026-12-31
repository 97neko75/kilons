#include "common.h"
#if defined(__linux__)
extern void sync(void);
#endif
int main(int argc,char **argv)
{
    if(argc!=1)return usage("sync");
    (void)argv;
    sync();
    return 0;
}
