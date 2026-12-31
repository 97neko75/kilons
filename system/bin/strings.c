#include "common.h"
int main(int argc,char **argv)
{
    unsigned long min=4;int c,failed=0;
    while((c=getopt(argc,argv,"n:"))!=-1) {
        if(c!='n' || number(optarg,10,&min)<0 || !min || min>1048576)
            return usage("strings [-n minimum] [file ...]");
    }
    char *prefix=malloc(min);
    if(!prefix)return complain("strings");
    int i=optind;
    do {
        const char *path=argv[i];FILE *f=input_file(path);
        if(!f){failed=complain(path);continue;}
        size_t n=0;int active=0;
        while((c=fgetc(f))!=EOF) {
            if((c>=32 && c<=126) || c=='\t') {
                if(!active && n<min)prefix[n++]=(char)c;
                if(n==min && !active) {fwrite(prefix,1,n,stdout);active=1;}
                else if(active && n==min) { /* first min bytes already emitted */
                    n++;putchar(c);
                } else if(active)putchar(c);
            } else {
                if(active)putchar('\n');
                n=0;active=0;
            }
        }
        if(active)putchar('\n');
        failed|=finish_input(f,path);
    }while(++i<argc);
    free(prefix);return failed|finish_output();
}
