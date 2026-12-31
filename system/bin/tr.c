#include "common.h"

struct set {unsigned char bytes[256];size_t n;};
static void append(struct set *s,unsigned c){if(s->n<sizeof s->bytes)s->bytes[s->n++]=(unsigned char)c;}
static int escape(const char **p)
{
    const unsigned char *s=(const unsigned char *)*p;
    if(*s!='\\'){if(!*s)return -1;(*p)++;return *s;}
    s++;if(!*s)return -1;
    const char *codes="abfnrtv\\",*values="\a\b\f\n\r\t\v\\";
    const char *hit=strchr(codes,*s);
    int c;
    if(hit){c=(unsigned char)values[hit-codes];s++;}
    else if(*s>='0' && *s<='7') {
        c=0;for(int i=0;i<3 && *s>='0' && *s<='7';i++)c=c*8+*s++-'0';
        c&=255;
    } else c=*s++;
    *p=(const char *)s;return c;
}
static int in_class(const char *name,int c)
{
    if(!strcmp(name,"alnum"))return isalnum(c);
    if(!strcmp(name,"alpha"))return isalpha(c);
    if(!strcmp(name,"blank"))return isblank(c);
    if(!strcmp(name,"cntrl"))return iscntrl(c);
    if(!strcmp(name,"digit"))return isdigit(c);
    if(!strcmp(name,"graph"))return isgraph(c);
    if(!strcmp(name,"lower"))return islower(c);
    if(!strcmp(name,"print"))return isprint(c);
    if(!strcmp(name,"punct"))return ispunct(c);
    if(!strcmp(name,"space"))return isspace(c);
    if(!strcmp(name,"upper"))return isupper(c);
    if(!strcmp(name,"xdigit"))return isxdigit(c);
    return -1;
}
static int parse(struct set *out,const char *p)
{
    while(*p) {
        if(p[0]=='[' && p[1]==':') {
            const char *end=strstr(p+2,":]");
            if(!end || end-p>=34)return -1;
            char name[32];size_t n=(size_t)(end-p-2);memcpy(name,p+2,n);name[n]=0;
            for(int c=0;c<256;c++){int yes=in_class(name,c);if(yes<0)return -1;if(yes)append(out,(unsigned)c);}
            p=end+2;continue;
        }
        int a=escape(&p);if(a<0)return -1;
        if(*p=='-' && p[1]) {
            p++;int b=escape(&p);if(b<a)return -1;
            for(int c=a;c<=b;c++)append(out,(unsigned)c);
        } else append(out,(unsigned)a);
    }
    return 0;
}
int main(int argc,char **argv)
{
    int complement=0,del=0,squeeze=0,truncate=0,c;
    while((c=getopt(argc,argv,"cdst"))!=-1) {
        if(c=='c')complement=1;else if(c=='d')del=1;
        else if(c=='s')squeeze=1;else if(c=='t')truncate=1;
        else return usage("tr [-cdst] set1 [set2]");
    }
    int args=argc-optind;
    if(args<1 || args>2 || (del && !squeeze && args!=1) || (!del && !squeeze && args!=2) ||
       (del && squeeze && args!=2))return usage("tr [-cdst] set1 [set2]");
    struct set a={0},b={0};
    if(parse(&a,argv[optind])<0 || (args==2 && parse(&b,argv[optind+1])<0))
        return usage("tr [-cdst] set1 [set2]");
    unsigned char selected[256]={0},squeezed[256]={0},map[256];
    for(int i=0;i<256;i++)map[i]=(unsigned char)i;
    for(size_t i=0;i<a.n;i++)selected[a.bytes[i]]=1;
    if(complement) {
        memset(&a,0,sizeof a);
        for(int i=0;i<256;i++){selected[i]=!selected[i];if(selected[i])append(&a,(unsigned)i);}
    }
    if(!del && args==2) {
        if(!b.n && a.n)return usage("tr: empty replacement set");
        for(size_t i=0;i<a.n;i++) {
            if(i>=b.n && truncate)break;
            map[a.bytes[i]]=b.bytes[i<b.n?i:b.n-1];
        }
    }
    if(squeeze) {
        struct set *set=args==2?&b:&a;
        for(size_t i=0;i<set->n;i++)squeezed[set->bytes[i]]=1;
    }
    int last=-1;
    while((c=getchar())!=EOF) {
        if(del && selected[c])continue;
        int out=map[c];
        if(out==last && squeezed[out])continue;
        if(putchar(out)==EOF)return 1;
        last=out;
    }
    return (ferror(stdin)?complain("stdin"):0)|finish_output();
}
