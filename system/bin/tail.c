#include "common.h"
struct line {char *text; size_t cap,len;};
int main(int argc,char **argv)
{
    unsigned long count=10;
    int from_start=0,c,failed=0;
    const char *spec="tail [-n [+|-]lines] [file]";
    while((c=getopt(argc,argv,"n:"))!=-1) {
        if(c!='n')return usage(spec);
        from_start=*optarg=='+';
        if(number(optarg+(*optarg=='-' || from_start),10,&count)<0)return usage(spec);
    }
    if(argc-optind>1)return usage(spec);
    const char *path=argv[optind];
    FILE *f=input_file(path);
    if(!f)return complain(path);
    if(from_start) {
        while(count>1 && (c=fgetc(f))!=EOF)if(c=='\n')count--;
        while((c=fgetc(f))!=EOF)if(putchar(c)<0){failed=1;break;}
    } else if(count) {
        struct line *ring=calloc(count,sizeof *ring);
        if(!ring)return complain("tail");
        unsigned long next=0,used=0;
        for(;;) {
            struct line *item=&ring[next];
            char *line=NULL;
            size_t cap=0;
            ssize_t n=getline(&line,&cap,f);
            if(n<0) {
                if(!feof(f) && !ferror(f))failed=complain("tail");
                free(line);break;
            }
            free(item->text);
            *item=(struct line){line,cap,(size_t)n};
            if(++next==count)next=0;
            if(used<count)used++;
        }
        unsigned long start=used==count?next:0;
        for(unsigned long i=0;i<used;i++) {
            struct line *entry=&ring[(start+i)%count];
            if(fwrite(entry->text,1,entry->len,stdout)!=entry->len)failed=1;
            free(entry->text);
        }
        free(ring);
    }
    failed|=finish_input(f,path);
    return failed|finish_output();
}
