#include "common.h"
int main(int argc,char **argv)
{
    int serial=0,c,failed=0;const char *delim="\t";
    while((c=getopt(argc,argv,"sd:"))!=-1) {
        if(c=='s')serial=1;
        else if(c=='d')delim=optarg;
        else return usage("paste [-s] [-d delimiters] [file ...]");
    }
    size_t dlen=strlen(delim),dn=0;
    char *ds=malloc(dlen+1);if(!ds)return complain("paste");
    for(size_t i=0;i<dlen;i++) {
        int ch=(unsigned char)delim[i];
        if(ch=='\\' && i+1<dlen) {
            ch=(unsigned char)delim[++i];
            if(ch=='t')ch='\t';else if(ch=='n')ch='\n';else if(ch=='0')ch=0;
        }
        ds[dn++]=(char)ch;
    }
    size_t n=(size_t)(argc-optind);if(!n)n=1;
    FILE **fs=calloc(n,sizeof *fs);int *done=calloc(n,sizeof *done);
    if(!fs || !done){free(ds);free(fs);free(done);return complain("paste");}
    for(size_t i=0;i<n;i++) {
        const char *path=argc==optind?NULL:argv[optind+(int)i];
        fs[i]=input_file(path);
        if(!fs[i]){complain(path);failed=1;goto done;}
    }
    char *line=NULL;size_t cap=0;
    if(serial) {
        for(size_t i=0;i<n;i++) {
            ssize_t len;size_t col=0;int any=0;
            while((len=getline(&line,&cap,fs[i]))>=0) {
                if(any && dn && ds[col++%dn])putchar((unsigned char)ds[(col-1)%dn]);
                if(len && line[len-1]=='\n')len--;
                fwrite(line,1,(size_t)len,stdout);any=1;
            }
            if(putchar('\n')==EOF)failed=1;
        }
    } else {
        char **lines=calloc(n,sizeof *lines);
        size_t *caps=calloc(n,sizeof *caps);
        ssize_t *sizes=calloc(n,sizeof *sizes);
        if(!lines || !caps || !sizes){failed=complain("paste");free(lines);free(caps);free(sizes);goto done;}
        for(;;) {
            int any=0;
            for(size_t i=0;i<n;i++) {
                sizes[i]=-1;
                if(done[i])continue;
                sizes[i]=getline(&lines[i],&caps[i],fs[i]);
                if(sizes[i]<0){done[i]=1;continue;}
                any=1;
            }
            if(!any)break;
            for(size_t i=0;i<n;i++) {
                if(i && dn && ds[(i-1)%dn])putchar((unsigned char)ds[(i-1)%dn]);
                if(sizes[i]<0)continue;
                if(sizes[i] && lines[i][sizes[i]-1]=='\n')sizes[i]--;
                if(fwrite(lines[i],1,(size_t)sizes[i],stdout)!=(size_t)sizes[i])failed=1;
            }
            if(putchar('\n')==EOF || failed){failed=1;break;}
        }
        for(size_t i=0;i<n;i++)free(lines[i]);
        free(lines);free(caps);free(sizes);
    }
    free(line);
done:
    for(size_t i=0;i<n;i++)if(fs[i])failed|=finish_input(fs[i],argc==optind?NULL:argv[optind+(int)i]);
    free(ds);free(fs);free(done);return failed|finish_output();
}
