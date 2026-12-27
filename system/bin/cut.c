#include "common.h"

struct range {size_t first,last;};
static struct range *ranges;
static size_t len;

static int parse_list(const char *p)
{
    ranges=calloc(strlen(p)+1,sizeof *ranges);
    if(!ranges)return -1;
    while(*p) {
        char *end;
        unsigned long first=1,last;
        int start=isdigit((unsigned char)*p);
        errno=0;
        if(start){first=strtoul(p,&end,10);p=end;}
        if(!first || errno)return -1;
        last=first;
        if(*p=='-') {
            p++;
            if(isdigit((unsigned char)*p)){last=strtoul(p,&end,10);p=end;}
            else if(start)last=SIZE_MAX;
            else return -1;
        } else if(!start)return -1;
        if(errno || last<first)return -1;
        ranges[len++]=(struct range){first,last};
        if(!*p)break;
        if(*p!=',' && !isblank((unsigned char)*p))return -1;
        if(*p==',')p++;
        while(isblank((unsigned char)*p))p++;
        if(!*p)return -1;
    }
    return len?0:-1;
}

static int selected(size_t pos)
{
    for(size_t i=0;i<len;i++)if(pos>=ranges[i].first && pos<=ranges[i].last)return 1;
    return 0;
}

int main(int argc,char **argv)
{
    int mode=0,c,delim='\t',specified=0,suppress=0,failed=0;
    const char *spec="cut -b list | -c list | -f list [-d delim] [-s] [file ...]";
    while((c=getopt(argc,argv,"b:c:d:f:s"))!=-1) {
        if(c=='s')suppress=1;
        else if(c=='d' && optarg[0] && !optarg[1]){delim=(unsigned char)optarg[0];specified=1;}
        else if((c=='b'||c=='c'||c=='f') && !mode && !parse_list(optarg))mode=c;
        else return usage(spec);
    }
    if(!mode || (mode!='f' && (suppress || specified)))return usage(spec);
    int i=optind;
    do {
        const char *name=argv[i];
        FILE *in=input_file(name);
        if(!in){failed=complain(name);continue;}
        char *line=NULL;
        size_t cap=0;
        ssize_t n;
        while((n=getline(&line,&cap,in))>=0) {
            size_t size=n && line[n-1]=='\n'?(size_t)n-1:(size_t)n;
            if(mode!='f') {
                for(size_t j=0;j<size;j++)if(selected(j+1))putchar((unsigned char)line[j]);
            } else if(!memchr(line,delim,size)) {
                if(suppress)continue;
                fwrite(line,1,size,stdout);
            } else {
                size_t begin=0,field=1;
                int written=0;
                for(size_t j=0;j<=size;j++)if(j==size || (unsigned char)line[j]==delim) {
                    if(selected(field)) {
                        if(written)putchar(delim);
                        fwrite(line+begin,1,j-begin,stdout);
                        written=1;
                    }
                    field++;begin=j+1;
                }
            }
            putchar('\n');
        }
        free(line);
        if(!feof(in) && !ferror(in))failed=complain("cut");
        failed|=finish_input(in,name);
    } while(++i<argc);
    free(ranges);
    return failed|finish_output();
}
