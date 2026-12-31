#include "common.h"
int main(int argc,char **argv)
{
    unsigned long width=80;int spaces=0,bytes=0,c,failed=0;
    while((c=getopt(argc,argv,"bsw:"))!=-1) {
        if(c=='b')bytes=1;else if(c=='s')spaces=1;
        else if(c!='w' || number(optarg,10,&width)<0 || !width || width>1048576)
            return usage("fold [-bs] [-w width] [file ...]");
    }
    int i=optind;
    do {
        const char *path=argv[i];FILE *f=input_file(path);
        if(!f){failed=complain(path);continue;}
        char *line=NULL;size_t cap=0;ssize_t n;
        while((n=getline(&line,&cap,f))>=0) {
            size_t start=0,pos=0,col=0,last_space=SIZE_MAX;
            while(pos<(size_t)n) {
                unsigned char ch=(unsigned char)line[pos];
                if(ch=='\n'){fwrite(line+start,1,pos-start+1,stdout);pos++;start=pos;col=0;last_space=SIZE_MAX;continue;}
                size_t next=col+1;
                if(!bytes && ch=='\t')next=(col/8+1)*8;
                else if(!bytes && ch=='\b')next=col?col-1:0;
                else if(!bytes && ch=='\r')next=0;
                if(next>width && pos>start) {
                    size_t cut=spaces && last_space!=SIZE_MAX?last_space+1:pos;
                    fwrite(line+start,1,cut-start,stdout);putchar('\n');
                    start=pos=cut;col=0;last_space=SIZE_MAX;continue;
                }
                if(ch==' ' || ch=='\t')last_space=pos;
                col=next;pos++;
            }
            if(pos>start)fwrite(line+start,1,pos-start,stdout);
        }
        free(line);failed|=finish_input(f,path);
    }while(++i<argc);
    return failed|finish_output();
}
