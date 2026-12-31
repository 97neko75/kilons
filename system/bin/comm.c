#include "common.h"
struct line {char *p;size_t cap,n;int eof;};
static int advance(struct line *l,FILE *f)
{
    ssize_t n=getline(&l->p,&l->cap,f);
    if(n<0){l->eof=1;l->n=0;return ferror(f)?-1:0;}
    l->n=(size_t)n;if(l->n && l->p[l->n-1]=='\n')l->n--;
    l->eof=0;return 0;
}
static int order(const struct line *a,const struct line *b)
{
    size_t n=a->n<b->n?a->n:b->n;
    int r=memcmp(a->p,b->p,n);
    return r?r:(a->n>b->n)-(a->n<b->n);
}
int main(int argc,char **argv)
{
    int show[3]={1,1,1},c,failed=0;
    while((c=getopt(argc,argv,"123"))!=-1) {
        if(c<'1'||c>'3')return usage("comm [-123] file1 file2");
        show[c-'1']=0;
    }
    if(argc-optind!=2 || (!strcmp(argv[optind],"-") && !strcmp(argv[optind+1],"-")))
        return usage("comm [-123] file1 file2");
    FILE *a=input_file(argv[optind]),*b=input_file(argv[optind+1]);
    if(!a || !b){if(!a)complain(argv[optind]);if(!b)complain(argv[optind+1]);return 1;}
    struct line x={0},y={0};
    if(advance(&x,a)<0 || advance(&y,b)<0)failed=1;
    while(!failed && (!x.eof || !y.eof)) {
        int cmp=x.eof?1:y.eof?-1:order(&x,&y),col=cmp<0?0:cmp>0?1:2;
        struct line *l=cmp>0?&y:&x;
        if(show[col]) {
            for(int j=0;j<col;j++)if(show[j])putchar('\t');
            if(fwrite(l->p,1,l->n,stdout)!=l->n || putchar('\n')==EOF){failed=1;break;}
        }
        if(cmp<=0 && advance(&x,a)<0)failed=1;
        if(cmp>=0 && advance(&y,b)<0)failed=1;
    }
    free(x.p);free(y.p);
    failed|=finish_input(a,argv[optind]);failed|=finish_input(b,argv[optind+1]);
    return failed|finish_output();
}
