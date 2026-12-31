#ifndef KILONS_TABULATE_H
#define KILONS_TABULATE_H
#include "common.h"
static int tabulate(int argc,char **argv,int undo)
{
    unsigned long width=8;int all=0,c,failed=0;
    while((c=getopt(argc,argv,"at:"))!=-1) {
        if(c=='a' && undo)all=1;
        else if(c=='t' && !number(optarg,10,&width) && width && width<=256)all=1;
        else return usage(undo?"unexpand [-a] [-t width] [file ...]":"expand [-t width] [file ...]");
    }
    int i=optind;
    do {
        const char *path=argv[i];FILE *f=input_file(path);
        if(!f){failed=complain(path);continue;}
        size_t col=0,spaces=0;int initial=1;
        while((c=fgetc(f))!=EOF) {
            if(!undo) {
                if(c=='\t') {
                    size_t n=width-col%width;while(n--){putchar(' ');col++;}
                } else {putchar(c);if(c=='\n' || c=='\r')col=0;else if(c=='\b'){if(col)col--;}else col++;}
            } else {
                if(c==' ' && (all || initial)){spaces++;continue;}
                while(spaces) {
                    size_t n=width-col%width;
                    if(n>1 && spaces>=n){putchar('\t');col+=n;spaces-=n;}
                    else {putchar(' ');col++;spaces--;}
                }
                putchar(c);
                if(c=='\n' || c=='\r'){col=0;initial=1;}
                else if(c=='\t')col+=width-col%width;
                else if(c=='\b'){if(col)col--;}
                else {col++;initial=0;}
            }
        }
        while(spaces--){putchar(' ');col++;}
        failed|=finish_input(f,path);
    }while(++i<argc);
    return failed|finish_output();
}
#endif
