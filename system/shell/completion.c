/* Programmable completion for pksh. Specifications are kept in the shell and
 * the same generator serves compgen and the interactive line editor. */
#include "shell.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fnmatch.h>
#include <glob.h>
#include <grp.h>
#include <limits.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

enum { C_ALIAS=1u<<0,C_BUILTIN=1u<<1,C_COMMAND=1u<<2,C_DIR=1u<<3,
       C_FILE=1u<<4,C_FUNCTION=1u<<5,C_KEYWORD=1u<<6,C_VARIABLE=1u<<7,
       C_EXPORT=1u<<8,C_USER=1u<<9,C_GROUP=1u<<10 };
enum { O_DEFAULT=1,O_DIRNAMES=2,O_PLUSDIRS=4,O_NOSPACE=8,O_FILENAMES=16,
       O_NOQUOTE=32,O_NOSORT=64,O_BASHDEFAULT=128 };
struct spec {
    unsigned actions,options;
    char *words,*glob,*function,*command,*filter,*prefix,*suffix;
};
struct sh_completion { struct sh_completion *next; char *name; struct spec spec; };
static struct spec *active;
static const struct {const char *name;unsigned flag;} actions[]={
    {"alias",C_ALIAS},{"builtin",C_BUILTIN},{"command",C_COMMAND},
    {"directory",C_DIR},{"file",C_FILE},{"function",C_FUNCTION},
    {"keyword",C_KEYWORD},{"variable",C_VARIABLE},{"export",C_EXPORT},
    {"user",C_USER},{"group",C_GROUP},{NULL,0}};
static const struct {const char *name;unsigned flag;} options[]={
    {"bashdefault",O_BASHDEFAULT},{"default",O_DEFAULT},{"dirnames",O_DIRNAMES},
    {"filenames",O_FILENAMES},{"noquote",O_NOQUOTE},{"nosort",O_NOSORT},
    {"nospace",O_NOSPACE},{"plusdirs",O_PLUSDIRS},{NULL,0}};
static unsigned lookup_flag(const char *s,int option)
{
    if(option) {
        for(unsigned i=0;options[i].name;i++)if(!strcmp(s,options[i].name))return options[i].flag;
    } else {
        for(unsigned i=0;actions[i].name;i++)if(!strcmp(s,actions[i].name))return actions[i].flag;
    }
    return 0;
}
static void release_spec(struct spec *s)
{
    free(s->words);free(s->glob);free(s->function);free(s->command);
    free(s->filter);free(s->prefix);free(s->suffix);*s=(struct spec){0};
}
static int set_string(char **dest,const char *value)
{
    char *p=strdup(value);
    if(!p)return -1;
    free(*dest);*dest=p;return 0;
}
static struct sh_completion **slot(struct shell *sh,const char *name)
{
    struct sh_completion **p=&sh->completions;
    while(*p && strcmp((*p)->name,name))p=&(*p)->next;
    return p;
}
void sh_completion_cleanup(struct shell *sh)
{
    while(sh->completions) {
        struct sh_completion *c=sh->completions;sh->completions=c->next;
        free(c->name);release_spec(&c->spec);free(c);
    }
}
static int copy_spec(struct spec *out,const struct spec *in)
{
    struct spec copy={.actions=in->actions,.options=in->options};
    char **dest[]={&copy.words,&copy.glob,&copy.function,&copy.command,&copy.filter,&copy.prefix,&copy.suffix};
    char *const src[]={in->words,in->glob,in->function,in->command,in->filter,in->prefix,in->suffix};
    for(unsigned i=0;i<7;i++)if(src[i] && set_string(dest[i],src[i])<0){release_spec(&copy);return 1;}
    release_spec(out);*out=copy;return 0;
}
static int save_spec(struct shell *sh,const char *name,const struct spec *s)
{
    struct sh_completion **p=slot(sh,name),*c=*p;
    if(!c) {
        c=calloc(1,sizeof *c);
        if(!c || !(c->name=strdup(name))){free(c);return 1;}
        if(copy_spec(&c->spec,s)){free(c->name);free(c);return 1;}
        *p=c;return 0;
    }
    return copy_spec(&c->spec,s);
}
static void delete_spec(struct shell *sh,const char *name)
{
    struct sh_completion **p=slot(sh,name),*c=*p;
    if(c){*p=c->next;free(c->name);release_spec(&c->spec);free(c);}
}
struct results {
    char **items;size_t count,capacity;
    const struct spec *spec;
    const char *word;
    int prefix_filter;
};
static int add_raw(void *context,const char *name)
{
    struct results *r=context;
    if(!name || !*name)return 0;
    if(r->prefix_filter && strncmp(name,r->word,strlen(r->word)))return 0;
    const struct spec *s=r->spec;
    if(s->filter) {
        const char *pattern=s->filter;int invert=*pattern=='!';
        if(invert)pattern++;
        size_t size=strlen(pattern)+strlen(r->word)*strlen(pattern)+1;
        if(size>65536)return 1;
        char *expanded=malloc(size);
        if(!expanded)return 1;
        size_t n=0;
        for(;*pattern;pattern++) {
            if(*pattern=='&'){size_t len=strlen(r->word);memcpy(expanded+n,r->word,len);n+=len;}
            else expanded[n++]=*pattern;
        }
        expanded[n]=0;
        int match=fnmatch(expanded,name,0)==0;free(expanded);
        if(invert?!match:match)return 0;
    }
    const char *pre=s->prefix?s->prefix:"",*post=s->suffix?s->suffix:"";
    size_t a=strlen(pre),b=strlen(name),c=strlen(post);
    if(a+b+c>65536 || r->count>=4096)return 1;
    char *value=malloc(a+b+c+1);
    if(!value)return 1;
    memcpy(value,pre,a);memcpy(value+a,name,b);memcpy(value+a+b,post,c+1);
    for(size_t i=0;i<r->count;i++)if(!strcmp(r->items[i],value)){free(value);return 0;}
    if(r->count==r->capacity) {
        size_t cap=r->capacity?r->capacity*2:16;
        char **items=realloc(r->items,cap*sizeof *items);
        if(!items){free(value);return 1;}
        r->items=items;r->capacity=cap;
    }
    r->items[r->count++]=value;return 0;
}
static void clear_results(struct results *r)
{
    for(size_t i=0;i<r->count;i++)free(r->items[i]);
    free(r->items);
}
static int enumerate_names(struct shell *sh,struct results *r,enum sh_name_kind kind)
{
    const char *name;
    for(unsigned i=0;(name=sh_name_at(sh,kind,i));i++)if(add_raw(r,name))return 1;
    return 0;
}
/* Complete paths without relying on globbing the typed prefix. */
static int paths(struct results *r,const char *dir,const char *prefix,const char *lead,
                 int dirs,int commands)
{
    DIR *stream=opendir(*dir?dir:".");
    if(!stream)return 0;
    struct dirent *entry;int rc=0;
    while((entry=readdir(stream))) {
        const char *name=entry->d_name;
        if(!strcmp(name,".") || !strcmp(name,"..") || (*name=='.' && *prefix!='.') ||
           strncmp(name,prefix,strlen(prefix)))continue;
        char path[PATH_MAX],result[PATH_MAX];
        int n=snprintf(path,sizeof path,"%s%s%s",dir,*dir?"/":"",name);
        if(n<0 || (size_t)n>=sizeof path)continue;
        struct stat st;
        if(stat(path,&st)<0)continue;
        int directory=S_ISDIR(st.st_mode);
        if((dirs && !directory) || (commands && (directory || !S_ISREG(st.st_mode) || access(path,X_OK))))continue;
        n=snprintf(result,sizeof result,"%s%s",lead,name);
        if(n>=0 && (size_t)n<sizeof result && add_raw(r,result)){rc=1;break;}
    }
    closedir(stream);return rc;
}
static int file_names(struct results *r,int dirs)
{
    const char *slash=strrchr(r->word,'/');
    char dir[PATH_MAX],lead[PATH_MAX];const char *prefix=r->word;
    if(slash) {
        size_t n=(size_t)(slash-r->word)+1;
        if(n>=sizeof lead)return 1;
        memcpy(lead,r->word,n);lead[n]=0;
        memcpy(dir,r->word,n);dir[n]=0;
        prefix=slash+1;
    } else {dir[0]=0;lead[0]=0;}
    return paths(r,dir,prefix,lead,dirs,0);
}
/* Quote one shell argument for a completion command. */
static char *shell_quote(const char *s)
{
    size_t n=strlen(s);
    if(n>65536)return NULL;
    char *q=malloc(n*4+3),*out=q;
    if(!q)return NULL;
    *out++='\'';
    while(*s) {
        if(*s=='\''){memcpy(out,"'\\''",4);out+=4;}
        else *out++=*s;
        s++;
    }
    *out++='\'';*out=0;return q;
}
static char *completion_command(struct shell *sh,const char *source,const char *name,
                                const char *word,const char *previous,const char *line,
                                unsigned point,size_t count)
{
    char *a=shell_quote(name),*b=shell_quote(word),*c=shell_quote(previous),*d=shell_quote(line);
    char *program=NULL,*output=NULL;
    if(a && b && c && d && strlen(source)<=65536) {
        size_t n=strlen(source)+strlen(a)+strlen(b)+strlen(c)+strlen(d)+160;
        program=malloc(n);
        if(program) {
            int written=snprintf(program,n,
                "COMP_LINE=%s; COMP_POINT=%u; COMP_CWORD=%ld; "
                "export COMP_LINE COMP_POINT COMP_CWORD; %s %s %s %s",
                d,point,count?(long)count-1:-1L,source,a,b,c);
            if(written>=0 && (size_t)written<n)output=sh_capture_command(sh,program);
        }
    }
    free(a);free(b);free(c);free(d);free(program);return output;
}
static int command_names(struct shell *sh,struct results *r)
{
    if(enumerate_names(sh,r,SH_NAMES_BUILTIN) || enumerate_names(sh,r,SH_NAMES_ALIAS) ||
       enumerate_names(sh,r,SH_NAMES_FUNCTION))return 1;
    const char *path=sh_value(sh,"PATH");if(!path)path="/bin:/usr/bin";
    for(;;) {
        size_t len=strcspn(path,":");
        char dir[PATH_MAX];
        if(len<sizeof dir){memcpy(dir,path,len);dir[len]=0;if(paths(r,dir,r->word,"",0,1))return 1;}
        if(!path[len])break;
        path+=len+1;
    }
    return 0;
}
static int generate(struct shell *sh,struct spec *s,const char *name,const char *word,
                    const char *line,unsigned point,const char **words,size_t count,
                    struct results *r)
{
    r->spec=s;r->word=word;r->prefix_filter=1;
    unsigned flags=s->actions;
    const struct {unsigned flag;enum sh_name_kind kind;} map[]={
        {C_ALIAS,SH_NAMES_ALIAS},{C_BUILTIN,SH_NAMES_BUILTIN},{C_FUNCTION,SH_NAMES_FUNCTION},
        {C_KEYWORD,SH_NAMES_KEYWORD},{C_VARIABLE,SH_NAMES_VARIABLE},{C_EXPORT,SH_NAMES_EXPORT}};
    for(unsigned i=0;i<sizeof map/sizeof map[0];i++)
        if((flags&map[i].flag) && enumerate_names(sh,r,map[i].kind))return 1;
    if((flags&C_COMMAND) && command_names(sh,r))return 1;
    if((flags&C_DIR) && file_names(r,1))return 1;
    if((flags&C_FILE) && file_names(r,0))return 1;
    if(flags&C_USER) {
        setpwent();struct passwd *pw;
        while((pw=getpwent()))if(add_raw(r,pw->pw_name)){endpwent();return 1;}
        endpwent();
    }
    if(flags&C_GROUP) {
        setgrent();struct group *gr;
        while((gr=getgrent()))if(add_raw(r,gr->gr_name)){endgrent();return 1;}
        endgrent();
    }
    if(s->words && sh_expand_wordlist(sh,s->words,add_raw,r))return 1;
    if(s->glob) {
        glob_t g={0};int rc=glob(s->glob,0,NULL,&g);
        if(!rc) {
            r->prefix_filter=0;
            for(size_t i=0;i<g.gl_pathc;i++)if(add_raw(r,g.gl_pathv[i])){globfree(&g);return 1;}
            r->prefix_filter=1;
        }
        globfree(&g);
        if(rc && rc!=GLOB_NOMATCH)return 1;
    }
    if(s->function) {
        struct spec *previous=active;active=s;r->prefix_filter=0;
        int rc=sh_complete_function(sh,s->function,name,word,line,point,words,count,add_raw,r);
        active=previous;
        if(rc)return 1;
        r->prefix_filter=1;
    }
    if(s->command) {
        struct spec *previous=active;active=s;
        char *output=completion_command(sh,s->command,name,word,count>1?words[count-2]:"",
                                        line,point,count);active=previous;
        if(!output)return 1;
        r->prefix_filter=0;
        for(char *p=output,*end;p && *p;p=end) {
            end=strchr(p,'\n');if(end)*end++=0;
            if(add_raw(r,p)){free(output);return 1;}
        }
        free(output);
    }
    return 0;
}
static int parse_spec(int n,char **v,int *pos,struct spec *s,int *mode,int *key)
{
    int i=*pos;
    for(;i<n && v[i][0]=='-' && v[i][1];i++) {
        if(!strcmp(v[i],"--")){i++;break;}
        for(const char *p=v[i]+1;*p;p++) {
            unsigned flag=0;
            switch(*p) {
            case 'a':flag=C_ALIAS;break;case 'b':flag=C_BUILTIN;break;
            case 'c':flag=C_COMMAND;break;case 'd':flag=C_DIR;break;
            case 'f':flag=C_FILE;break;case 'k':flag=C_KEYWORD;break;
            case 'v':flag=C_VARIABLE;break;case 'u':flag=C_USER;break;
            case 'A':case 'o':case 'W':case 'G':case 'F':case 'C':
            case 'X':case 'P':case 'S': {
                if(p[1] || ++i>=n)return 2;
                const char *arg=v[i];
                if(*p=='A'){flag=lookup_flag(arg,0);if(!flag)return 2;}
                else if(*p=='o'){flag=lookup_flag(arg,1);if(!flag)return 2;s->options|=flag;flag=0;}
                else {
                    char **dest=*p=='W'?&s->words:*p=='G'?&s->glob:*p=='F'?&s->function:
                                *p=='C'?&s->command:*p=='X'?&s->filter:*p=='P'?&s->prefix:&s->suffix;
                    if(set_string(dest,arg)<0)return 1;
                }
                s->actions|=flag;break;
            }
            case 'p':*mode=1;break;case 'r':*mode=2;break;
            case 'D':case 'E':case 'I':*key=*p;break;
            default:return 2;
            }
            s->actions|=flag;
        }
    }
    *pos=i;return 0;
}
static int quote_arg(const char *s)
{
    char *args[]={"printf","%q",(char *)s,NULL};
    return sh_printf(3,args);
}
static int print_spec(const char *name,const struct spec *s)
{
    if(dprintf(1,"complete")<0)return 1;
    for(unsigned i=0;actions[i].name;i++)if(s->actions&actions[i].flag)
        if(dprintf(1," -A %s",actions[i].name)<0)return 1;
    for(unsigned i=0;options[i].name;i++)if(s->options&options[i].flag)
        if(dprintf(1," -o %s",options[i].name)<0)return 1;
    const char *values[]={s->words,s->glob,s->function,s->command,s->filter,s->prefix,s->suffix};
    const char letters[]="WGFCXPS";
    for(unsigned i=0;i<7;i++)if(values[i]) {
        if(dprintf(1," -%c ",letters[i])<0 || quote_arg(values[i]))return 1;
    }
    if(name[0]=='@' && !name[2])return dprintf(1," -%c\n",name[1])<0;
    return dprintf(1," ")<0 || quote_arg(name) || dprintf(1,"\n")<0;
}
static int print_result(void *ctx,const char *s)
{
    (void)ctx;return dprintf(1,"%s\n",s)<0;
}
static int run_gen(struct shell *sh,struct spec *s,const char *name,const char *word,
                   const char *line,unsigned point,const char **words,size_t count,
                   int (*emit)(void *,const char *),void *context,int *opts)
{
    struct results r={0};
    int rc=generate(sh,s,name,word,line,point,words,count,&r);
    if(opts)*opts=(int)s->options;
    if(!rc)for(size_t i=0;i<r.count;i++)if(emit(context,r.items[i])){rc=1;break;}
    int found=r.count!=0;clear_results(&r);
    return rc?1:found?0:1;
}
static int compgen(struct shell *sh,int n,char **v)
{
    struct spec s={0};int pos=1,mode=0,key=0,rc=parse_spec(n,v,&pos,&s,&mode,&key);
    if(!rc && (mode || key || n-pos>1))rc=2;
    if(!rc)rc=run_gen(sh,&s,"compgen",pos<n?v[pos]:"","",0,NULL,0,print_result,NULL,NULL);
    release_spec(&s);return rc;
}
static int complete(struct shell *sh,int n,char **v)
{
    struct spec s={0};int pos=1,mode=0,key=0,rc=parse_spec(n,v,&pos,&s,&mode,&key);
    if(rc){release_spec(&s);return rc;}
    char special[]={ '@',(char)key,0 };
    if(key && pos<n){release_spec(&s);return 2;}
    if(mode==2 && pos==n && !key) {
        sh_completion_cleanup(sh);
    } else if(mode==1 || (!mode && pos==n && !key)) {
        if(key) {
            struct sh_completion *c=*slot(sh,special);
            rc=c?print_spec(c->name,&c->spec):1;
        } else if(pos<n)for(;pos<n;pos++) {
            struct sh_completion *c=*slot(sh,v[pos]);
            if(!c || print_spec(c->name,&c->spec))rc=1;
        } else for(struct sh_completion *c=sh->completions;c;c=c->next)
            if(print_spec(c->name,&c->spec)){rc=1;break;}
    } else if(mode==2) {
        if(key)delete_spec(sh,special);
        else for(;pos<n;pos++)delete_spec(sh,v[pos]);
    } else if(key)rc=save_spec(sh,special,&s);
    else for(;pos<n;pos++)if(save_spec(sh,v[pos],&s))rc=1;
    release_spec(&s);return rc;
}
static int compopt(struct shell *sh,int n,char **v)
{
    unsigned set=0,unset=0;int key=0,i=1;
    for(;i<n;i++) {
        if(!strcmp(v[i],"-o") || !strcmp(v[i],"+o")) {
            int on=v[i][0]=='-';
            if(++i>=n)return 2;
            unsigned flag=lookup_flag(v[i],1);if(!flag)return 2;
            if(on)set|=flag;else unset|=flag;
        } else if(!strcmp(v[i],"-D") || !strcmp(v[i],"-E") || !strcmp(v[i],"-I"))key=v[i][1];
        else if(!strcmp(v[i],"--")){i++;break;}
        else if(v[i][0]=='-' || v[i][0]=='+')return 2;
        else break;
    }
    char special[]={'@',(char)key,0};
    int rc=0;
    if(i==n && !key) {
        if(!active)return 1;
        active->options=(active->options|set)&~unset;return 0;
    }
    do {
        const char *name=key?special:v[i++];
        struct sh_completion *c=*slot(sh,name);
        if(!c){rc=1;if(key)break;continue;}
        c->spec.options=(c->spec.options|set)&~unset;
        if(!(set|unset)) {
            if(dprintf(1,"compopt")<0)return 1;
            for(unsigned j=0;options[j].name;j++)
                if(dprintf(1," %co %s",c->spec.options&options[j].flag?'-':'+',
                           options[j].name)<0)return 1;
            if(name[0]=='@' && !name[2]) {
                if(dprintf(1," -%c\n",name[1])<0)return 1;
            } else if(dprintf(1," ")<0 || quote_arg(name) || dprintf(1,"\n")<0)return 1;
        }
        if(key)break;
    }while(i<n);
    return rc;
}
int sh_completion_builtin(struct shell *sh,int n,char **v)
{
    if(!strcmp(v[0],"compgen"))return compgen(sh,n,v);
    if(!strcmp(v[0],"complete"))return complete(sh,n,v);
    if(!strcmp(v[0],"compopt"))return compopt(sh,n,v);
    return -1;
}
int sh_complete_line(struct shell *sh,const char *command,unsigned point,const char *line,
                     int (*emit)(void *,const char *),void *context,int *opts)
{
    /* Tokenize the current simple command for COMP_WORDS. Preserve empty
     * current words after whitespace. The editor handles quoting on insertion. */
    if(point>strlen(line) || point>65535)return 1;
    char *copy=strndup(line,point);
    if(!copy)return 1;
    const char *words[256];size_t count=0;char *p=copy,*start=copy;
    int quote=0,escape=0,inword=0;
    while(*p) {
        char c=*p;
        if(!quote && !escape && strchr(";|&",c)){count=0;inword=0;*p++=0;continue;}
        if(!quote && !escape && isspace((unsigned char)c)){inword=0;*p++=0;continue;}
        if(!inword) {
            if(count==256){free(copy);return 1;}
            words[count++]=p;inword=1;
        }
        if(escape)escape=0;
        else if(c=='\\' && quote!='\'')escape=1;
        else if(quote){if(c==quote)quote=0;}
        else if(c=='\'' || c=='"')quote=c;
        p++;
    }
    (void)start;
    if(!inword) {
        if(count==256){free(copy);return 1;}
        words[count++]="";
    }
    const char *key=count==1 && !*words[0]?"@E":count==1?"@I":command;
    struct sh_completion *c=*slot(sh,key);
    if(!c && count>1)c=*slot(sh,"@D");
    if(!c){free(copy);return -1;}
    /* Copy the spec since a completion function can change registrations. */
    struct spec spec={0};
    if(copy_spec(&spec,&c->spec)){free(copy);return 1;}
    int rc=run_gen(sh,&spec,command,words[count-1],line,point,words,count,emit,context,opts);
    release_spec(&spec);free(copy);
    return rc?1:0;
}
