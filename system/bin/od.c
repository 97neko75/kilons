#include "common.h"
/* Byte-oriented dump, with an octal, decimal, hex or character view. */
int main(int argc,char **argv)
{
    int format='o',noaddr=0,c,failed=0;unsigned long skip=0,limit=ULONG_MAX;
    while((c=getopt(argc,argv,"A:t:j:N:bcx"))!=-1) {
        if(c=='A' && strlen(optarg)==1 && *optarg=='n')noaddr=1;
        else if(c=='A' && strlen(optarg)==1 && *optarg=='o')noaddr=0;
        else if(c=='t' && (!strcmp(optarg,"x1") || !strcmp(optarg,"o1") ||
                            !strcmp(optarg,"u1") || !strcmp(optarg,"c")))format=*optarg;
        else if(c=='b')format='o';else if(c=='c')format='c';else if(c=='x')format='x';
        else if(c=='j' && !number(optarg,0,&skip)){}
        else if(c=='N' && !number(optarg,0,&limit)){}
        else return usage("od [-bcx] [-A n|o] [-t x1|o1|u1|c] [-j offset] [-N bytes] [file ...]");
    }
    unsigned char data[16];size_t used=0;unsigned long pos=skip,total=0;int i=optind;
    do {
        const char *path=argv[i];FILE *f=input_file(path);
        if(!f){failed=complain(path);continue;}
        while((c=fgetc(f))!=EOF && skip)skip--;
        if(c!=EOF)ungetc(c,f);
        while(total<limit && (c=fgetc(f))!=EOF) {
            data[used++]=(unsigned char)c;total++;
            if(used<sizeof data)continue;
            if(!noaddr)printf("%07lo",pos);
            for(size_t j=0;j<used;j++) {
                if(format=='x')printf(" %02x",data[j]);
                else if(format=='u')printf(" %3u",(unsigned)data[j]);
                else if(format=='c') {
                    int v=data[j];if(v=='\n')fputs("  \\n",stdout);else if(v=='\t')fputs("  \\t",stdout);
                    else if(v=='\r')fputs("  \\r",stdout);else if(v>=32 && v<127)printf("   %c",v);
                    else printf(" %03o",v);
                } else printf(" %03o",data[j]);
            }
            putchar('\n');pos+=used;used=0;
        }
        failed|=finish_input(f,path);
    }while(++i<argc && total<limit);
    if(used) {
        if(!noaddr)printf("%07lo",pos);
        for(size_t j=0;j<used;j++) {
            if(format=='x')printf(" %02x",data[j]);
            else if(format=='u')printf(" %3u",(unsigned)data[j]);
            else if(format=='c') {
                int v=data[j];if(v=='\n')fputs("  \\n",stdout);else if(v=='\t')fputs("  \\t",stdout);
                else if(v=='\r')fputs("  \\r",stdout);else if(v>=32 && v<127)printf("   %c",v);
                else printf(" %03o",v);
            } else printf(" %03o",data[j]);
        }
        putchar('\n');pos+=used;
    }
    if(!noaddr)printf("%07lo\n",pos);
    return failed|finish_output();
}
