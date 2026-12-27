#include "common.h"
struct counts {unsigned long lines,words,bytes;};
static int lines,words,bytes;
static void display(struct counts n,const char *file)
{
    if(lines)printf("%lu",n.lines);
    if(words)printf("%s%lu",lines?" ":"",n.words);
    if(bytes)printf("%s%lu",lines || words?" ":"",n.bytes);
    if(file)printf(" %s",file);
    putchar('\n');
}

int main(int argc,char **argv)
{
    int c,failed=0;
    while((c=getopt(argc,argv,"clmw"))!=-1) {
        if(c=='l')lines=1;
        else if(c=='w')words=1;
        else if(c=='c' || c=='m')bytes=1; /* C locale */
        else return usage("wc [-clmw] [file ...]");
    }
    if(!lines && !words && !bytes)lines=words=bytes=1;
    struct counts sum={0};
    int i=optind;
    do {
        const char *name=argv[i];
        FILE *f=input_file(name);
        if(!f){failed=complain(name);continue;}
        int inword=0;
        struct counts n={0};
        unsigned char buf[4096];
        size_t count;
        while((count=fread(buf,1,sizeof buf,f))) {
            n.bytes+=count;
            for(size_t j=0;j<count;j++) {
                n.lines+=buf[j]=='\n';
                int word=!isspace(buf[j]);
                n.words+=word && !inword;
                inword=word;
            }
        }
        failed|=finish_input(f,name);
        display(n,name);
        sum.lines+=n.lines;sum.words+=n.words;sum.bytes+=n.bytes;
    } while(++i<argc);
    if(argc-optind>1)display(sum,"total");
    return failed|finish_output();
}
