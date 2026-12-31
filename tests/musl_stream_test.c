#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
int main(void) {
    char buf[8]={0};
    FILE *f=fmemopen(buf,sizeof buf,"w+");
    assert(f && fputs("hello",f)>=0 && !fflush(f) && !fseek(f,0,SEEK_SET));
    assert(fgetc(f)=='h' && !fclose(f));
    char *out=NULL; size_t size=0;
    f=open_memstream(&out,&size);
    assert(f && fprintf(f,"%d:%s",42,"test")==7 && !fclose(f));
    assert(size==7 && !strcmp(out,"42:test"));free(out);
    puts("musl-stream: PASS");return 0;
}
