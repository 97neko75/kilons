#include "common.h"

/* Byte order in the C locale. Strip the ending newline before comparing. */
struct row { char *text; size_t length; };
static int reverse,fold,skip_blanks;

static int compare(const void *left,const void *right)
{
    const struct row *a=left,*b=right;
    size_t i=0,j=0;
    if(skip_blanks) {
        while(i<a->length && isblank((unsigned char)a->text[i]))i++;
        while(j<b->length && isblank((unsigned char)b->text[j]))j++;
    }
    while(i<a->length && j<b->length) {
        int x=(unsigned char)a->text[i++],y=(unsigned char)b->text[j++];
        if(fold){x=toupper(x);y=toupper(y);}
        if(x!=y)return reverse?y-x:x-y;
    }
    int result=(i<a->length)-(j<b->length);
    return reverse?-result:result;
}

int main(int argc,char **argv)
{
    int unique=0,c;
    const char *output=NULL;
    while((c=getopt(argc,argv,"bfro:u"))!=-1) {
        if(c=='b')skip_blanks=1;
        else if(c=='r')reverse=1;
        else if(c=='u')unique=1;
        else if(c=='f')fold=1;
        else if(c=='o')output=optarg;
        else return usage("sort [-bfru] [-o output] [file ...]");
    }
    struct row *rows=NULL;
    size_t len=0,allocated=0;
    int i=optind;
    do {
        const char *path=argv[i];
        FILE *f=input_file(path);
        if(!f){perror(path);return 2;}
        char *line=NULL;
        size_t cap=0;
        ssize_t n;
        while((n=getline(&line,&cap,f))>=0) {
            if(len==allocated) {
                if(allocated>SIZE_MAX/(2*sizeof *rows)){errno=ENOMEM;perror("sort");return 2;}
                allocated=allocated?allocated*2:32;
                struct row *next=realloc(rows,allocated*sizeof *rows);
                if(!next){perror("sort");return 2;}
                rows=next;
            }
            if(n && line[n-1]=='\n')n--;
            char *copy=malloc((size_t)n+1);
            if(!copy){perror("sort");return 2;}
            memcpy(copy,line,n);copy[n]=0;
            rows[len++]=(struct row){copy,(size_t)n};
        }
        free(line);
        if(!feof(f)){perror("sort");return 2;}
        if(finish_input(f,path))return 2;
    } while(++i<argc);
    if(len)qsort(rows,len,sizeof *rows,compare);
    FILE *out=output?fopen(output,"w"):stdout;
    if(!out){perror(output);return 2;}
    for(size_t k=0;k<len;k++) {
        if(unique && k && !compare(&rows[k-1],&rows[k]))continue;
        if(fwrite(rows[k].text,1,rows[k].length,out)!=rows[k].length || fputc('\n',out)==EOF) {
            perror("sort");return 2;
        }
    }
    for(size_t k=0;k<len;k++)free(rows[k].text);
    free(rows);
    if((out==stdout?fflush(out):fclose(out))<0){perror("sort");return 2;}
    return 0;
}
