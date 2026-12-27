#include "common.h"

static int mode;
static int emit(FILE *out,const char *line,size_t length,unsigned long count)
{
    if((mode=='u' && count>1) || (mode=='d' && count==1))return 0;
    if(mode=='c' && fprintf(out,"%4lu ",count)<0)return -1;
    return fwrite(line,1,length,out)==length?0:-1;
}

int main(int argc,char **argv)
{
    int c,failed=0;
    const char *spec="uniq [-c | -d | -u] [input [output]]";
    while((c=getopt(argc,argv,"cdu"))!=-1) {
        if(c=='?' || (mode && mode!=c))return usage(spec);
        mode=c;
    }
    if(argc-optind>2)return usage(spec);
    FILE *in=input_file(argv[optind]);
    if(!in)return complain(argv[optind]);
    FILE *out=stdout;
    if(argc-optind==2) {
        struct stat a,b;
        if(!fstat(fileno(in),&a) && !stat(argv[optind+1],&b) &&
           a.st_ino==b.st_ino && a.st_dev==b.st_dev) {
            dprintf(2,"uniq: input and output must differ\n");return 1;
        }
        out=fopen(argv[optind+1],"w");
        if(!out)return complain(argv[optind+1]);
    }
    char *previous=NULL,*next=NULL;
    size_t cap=0,prev_cap=0,prev_len=0;
    unsigned long count=0;
    ssize_t n;
    while((n=getline(&next,&cap,in))>=0) {
        if(count && prev_len==(size_t)n && !memcmp(previous,next,prev_len)){count++;continue;}
        if(count && emit(out,previous,prev_len,count)<0){failed=complain("uniq");break;}
        char *tmp=previous;previous=next;next=tmp;
        size_t tmp_cap=prev_cap;prev_cap=cap;cap=tmp_cap;
        prev_len=(size_t)n;count=1;
    }
    if(!failed && !feof(in) && !ferror(in))failed=complain("uniq");
    if(!failed && count && emit(out,previous,prev_len,count)<0)failed=complain("uniq");
    free(previous);free(next);
    failed|=finish_input(in,argv[optind]);
    if(out!=stdout && fclose(out)<0)failed=complain("uniq");
    return failed|finish_output();
}
