#include "common.h"
struct row {char *p;size_t n;};
int main(int argc,char **argv)
{
    int failed=0,i=1;
    do {
        const char *path=argv[i];FILE *f=input_file(path);
        if(!f){failed=complain(path);continue;}
        struct row *rows=NULL;size_t len=0,cap=0;
        for(;;) {
            char *line=NULL;size_t size=0;ssize_t n=getline(&line,&size,f);
            if(n<0){free(line);break;}
            if(len==cap) {
                if(cap>SIZE_MAX/(2*sizeof *rows)){errno=ENOMEM;failed=complain("tac");free(line);break;}
                size_t next=cap?cap*2:32;struct row *p=realloc(rows,next*sizeof *rows);
                if(!p){failed=complain("tac");free(line);break;}rows=p;cap=next;
            }
            rows[len++]=(struct row){line,(size_t)n};
        }
        failed|=finish_input(f,path);
        while(len) {
            struct row r=rows[--len];
            if(!failed && fwrite(r.p,1,r.n,stdout)!=r.n)failed=1;
            free(r.p);
        }
        free(rows);
    }while(++i<argc);
    return failed|finish_output();
}
