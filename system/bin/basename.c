#include "common.h"
int main(int argc,char **argv)
{
    int i=argc>1 && !strcmp(argv[1],"--")?2:1;
    if(argc-i<1 || argc-i>2)return usage("basename string [suffix]");
    char *base=last_component(argv[i]);
    if(argc-i==2) {
        size_t n=strlen(base),m=strlen(argv[i+1]);
        if(n>m && !strcmp(base+n-m,argv[i+1]))base[n-m]=0;
    }
    puts(*base?base:".");
    return finish_output();
}
