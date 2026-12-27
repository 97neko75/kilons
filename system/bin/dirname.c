#include "common.h"
int main(int argc,char **argv)
{
    int i=argc>1 && !strcmp(argv[1],"--")?2:1;
    if(argc!=i+1)return usage("dirname string");
    char *s=argv[i];
    size_t len=strlen(s);
    while(len>1 && s[len-1]=='/')len--;
    while(len && s[len-1]!='/')len--;
    while(len>1 && s[len-1]=='/')len--;
    s[len]=0;
    puts(len?s:".");
    return finish_output();
}
