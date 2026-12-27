#include "common.h"
int main(int argc,char **argv)
{
    unsigned long count=10;
    int bytes=0,failed=0,c,printed=0;
    while((c=getopt(argc,argv,"n:c:"))!=-1) {
        if(c=='?' || number(optarg,10,&count)<0)return usage("head [-n lines | -c bytes] [file ...]");
        bytes=c=='c';
    }
    int i=optind;
    do {
        const char *name=argv[i];
        FILE *f=input_file(name);
        if(!f){failed=complain(name);continue;}
        if(argc-optind>1)printf("%s==> %s <==\n",printed++?"\n":"",name);
        unsigned long left=count;
        while(left && (c=fgetc(f))!=EOF) {
            if(putchar(c)==EOF){failed=complain("head");break;}
            if(bytes || c=='\n')left--;
        }
        failed|=finish_input(f,name);
    } while(++i<argc);
    return failed|finish_output();
}
