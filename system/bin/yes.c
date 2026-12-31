#include "common.h"
int main(int argc,char **argv)
{
    char *line=NULL;size_t len=0,cap=0;
    for(int i=1;i<(argc>1?argc:2);i++) {
        const char *s=argc>1?argv[i]:"y";
        size_t n=strlen(s);
        if(n>SIZE_MAX-len-2){errno=ENOMEM;return complain("yes");}
        if(len+n+2>cap) {
            cap=len+n+2;char *next=realloc(line,cap);
            if(!next){free(line);return complain("yes");}line=next;
        }
        if(i>1)line[len++]=' ';
        memcpy(line+len,s,n);len+=n;
    }
    line[len++]='\n';
    /* Repeat whole lines so a short write never changes the stream. */
    size_t copies=4096/len;if(!copies)copies=1;
    char *block=malloc(len*copies);
    if(!block){free(line);return complain("yes");}
    for(size_t i=0;i<copies;i++)memcpy(block+i*len,line,len);
    free(line);
    while(!send_bytes(1,block,len*copies)){}
    free(block);return errno==EPIPE?0:complain("yes");
}
