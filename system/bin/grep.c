#include "common.h"
#include <regex.h>
#include <dirent.h>

struct pattern {char *text;regex_t re;};
static struct pattern *patterns;
static size_t count,cap;
static int extended,fixed,ignore,whole;
static int add_pattern(const char *s)
{
    if(count==cap) {
        size_t n=cap?cap*2:8;
        if(n<cap || n>SIZE_MAX/sizeof *patterns){errno=ENOMEM;return -1;}
        struct pattern *p=realloc(patterns,n*sizeof *p);
        if(!p)return -1;
        patterns=p;cap=n;
    }
    char *copy=malloc(strlen(s)+1);if(!copy)return -1;
    strcpy(copy,s);patterns[count++].text=copy;return 0;
}
static int literal(const char *s,const char *p)
{
    size_t n=strlen(p),len=strlen(s);
    if(whole && n!=len)return 0;
    for(size_t i=0;i+n<=len;i++) {
        size_t j=0;
        while(j<n && (ignore?tolower((unsigned char)s[i+j])==tolower((unsigned char)p[j]):s[i+j]==p[j]))j++;
        if(j==n)return 1;
    }
    return 0;
}
static int invert,numbered,files,onlycount,quiet,filename,failed,matched;
static int recursive,follow_links,suppress,nfiles;
struct ancestor {dev_t dev;ino_t ino;const struct ancestor *parent;};
static void visit(const char *path,unsigned depth,const struct ancestor *parents)
{
    if(quiet && matched)return;
    if(depth>256){errno=ELOOP;if(!suppress)complain(path);
            failed=1;return;}
    if(path && strcmp(path,"-")){
        struct stat st;
        if((depth && !follow_links?lstat(path,&st):stat(path,&st))<0){
            if(!suppress)complain(path);
            failed=1;return;
        }
        if(depth && !follow_links && S_ISLNK(st.st_mode))return;
        if(S_ISDIR(st.st_mode)){
            if(!recursive){errno=EISDIR;if(!suppress)complain(path);
            failed=1;return;}
            for(const struct ancestor *p=parents;p;p=p->parent)
                if(p->dev==st.st_dev && p->ino==st.st_ino)return;
            DIR *d=opendir(path);if(!d){if(!suppress)complain(path);
            failed=1;return;}
            struct ancestor here={st.st_dev,st.st_ino,parents};
            for(;;){
                errno=0;struct dirent *e=readdir(d);
                if(!e){if(errno){if(!suppress)complain(path);failed=1;}break;}
                if(!strcmp(e->d_name,".") || !strcmp(e->d_name,".."))continue;
                char child[PATH_MAX];size_t n=strlen(path);
                int len=snprintf(child,sizeof child,"%s%s%s",path,n && path[n-1]=='/'?"":"/",e->d_name);
                if(len<0 || (size_t)len>=sizeof child){failed=1;continue;}
                visit(child,depth+1,&here);
                if(quiet && matched)break;
            }
            if(closedir(d)<0){if(!suppress)complain(path);failed=1;}
            return;
        }
    }
    FILE *f=input_file(path);
    if(!f){if(!suppress)complain(path);
            failed=1;return;}
        const char *label=path && strcmp(path,"-")?path:"(standard input)";
        char *line=NULL;size_t size=0;ssize_t n;unsigned long lineno=0,hits=0;
        while((n=getline(&line,&size,f))>=0) {
            lineno++;
            int newline=n && line[n-1]=='\n';
            if(newline)line[--n]=0;
            if(memchr(line,0,(size_t)n)){dprintf(2,"grep: %s: binary input\n",label);failed=1;break;}
            int hit=0;
            for(size_t k=0;k<count && !hit;k++) {
                if(fixed)hit=literal(line,patterns[k].text);
                else {
                    regmatch_t m;int rc=regexec(&patterns[k].re,line,1,&m,0);
                    if(!rc)hit=!whole || (m.rm_so==0 && m.rm_eo==n);
                    else if(rc!=REG_NOMATCH){dprintf(2,"grep: match failed\n");failed=1;break;}
                }
            }
            if(hit==invert)continue;
            matched=1;hits++;
            if(quiet){free(line);finish_input(f,path);return;}
            if(files){puts(label);break;}
            if(onlycount)continue;
            if(filename>0 || (!filename && (nfiles>1 || recursive)))printf("%s:",label);
            if(numbered)printf("%lu:",lineno);
            if(fwrite(line,1,(size_t)n,stdout)!=(size_t)n || putchar('\n')==EOF){failed=1;break;}
        }
        if(onlycount && !files) {
            if(filename>0 || (!filename && (nfiles>1 || recursive)))printf("%s:",label);
            printf("%lu\n",hits);
        }
        free(line);failed|=finish_input(f,path);
}
int main(int argc,char **argv)
{
    int c,explicit_pattern=0;
    const char *spec="grep [-EFivnclqxhHrRs] [-e pattern] [-f file] [pattern] [file ...]";
    while((c=getopt(argc,argv,"EFivnclqxhHrRse:f:"))!=-1) {
        switch(c) {
        case 'E':extended=1;break;
        case 'F':fixed=1;break;
        case 'i':ignore=1;break;
        case 'v':invert=1;break;
        case 'n':numbered=1;break;
        case 'c':onlycount=1;break;
        case 'l':files=1;break;
        case 'q':quiet=1;break;
        case 'x':whole=1;break;
        case 'h':filename=-1;break;
        case 'H':filename=1;break;
        case 'r':recursive=1;break;
        case 'R':recursive=follow_links=1;break;
        case 's':suppress=1;break;
        case 'e':explicit_pattern=1;if(add_pattern(optarg)<0)return complain("grep");break;
        case 'f': {
            explicit_pattern=1;FILE *f=input_file(optarg);
            if(!f){complain(optarg);return 2;}
            char *s=NULL;size_t n=0;ssize_t len;
            while((len=getline(&s,&n,f))>=0) {
                if(len && s[len-1]=='\n')s[--len]=0;
                if(add_pattern(s)<0){free(s);complain("grep");return 2;}
            }
            free(s);if(finish_input(f,optarg))return 2;break;
        }
        default:return usage(spec);
        }
    }
    if(!explicit_pattern) {
        if(optind==argc)return usage(spec);
        if(add_pattern(argv[optind++])<0)return complain("grep");
    }
    if(extended && fixed)return usage(spec);
    size_t compiled=0;
    if(!fixed)for(;compiled<count;compiled++) {
        int flags=(extended?REG_EXTENDED:0)|(ignore?REG_ICASE:0);
        int rc=regcomp(&patterns[compiled].re,patterns[compiled].text,flags);
        if(rc) {
            char error[128];regerror(rc,&patterns[compiled].re,error,sizeof error);
            dprintf(2,"grep: %s\n",error);return 2;
        }
    }
    nfiles=argc-optind;
    if(!nfiles){if(recursive)visit(".",0,NULL);else visit(NULL,0,NULL);}
    else for(int i=optind;i<argc && !(quiet && matched);i++)visit(argv[i],0,NULL);
    for(size_t k=0;k<compiled;k++)regfree(&patterns[k].re);
    for(size_t k=0;k<count;k++)free(patterns[k].text);
    free(patterns);
    if(finish_output() || failed)return 2;
    return matched?0:1;
}
