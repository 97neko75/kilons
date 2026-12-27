#include "common.h"
int main(int argc,char **argv)
{
    unsigned long mode;
    int i=argc>1 && !strcmp(argv[1],"--")?2:1;
    if(argc<i+2 || number(argv[i],8,&mode)<0 || mode>07777)return usage("chmod octal file ...");
    int failed=0;
    while(++i<argc)if(chmod(argv[i],mode)<0)failed=complain(argv[i]);
    return failed;
}
