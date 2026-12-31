#include "common.h"
/* Reverse UTF-8 code points, retaining invalid bytes as individual units. */
int main(int argc,char **argv)
{
    int failed=0,i=1;
    do {
        const char *path=argv[i];FILE *f=input_file(path);
        if(!f){failed=complain(path);continue;}
        char *line=NULL;size_t cap=0;ssize_t n;
        while((n=getline(&line,&cap,f))>=0) {
            size_t end=(size_t)n;
            int newline=end && line[end-1]=='\n';if(newline)end--;
            while(end) {
                size_t start=end-1;
                while(start && ((unsigned char)line[start]&0xc0)==0x80 && end-start<4)start--;
                if(fwrite(line+start,1,end-start,stdout)!=end-start){failed=1;break;}
                end=start;
            }
            if(newline && putchar('\n')==EOF)failed=1;
            if(failed)break;
        }
        free(line);failed|=finish_input(f,path);
    }while(++i<argc);
    return failed|finish_output();
}
