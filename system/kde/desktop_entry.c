/* Desktop Entry parsing and launch support. See the freedesktop Desktop Entry
 * Specification, https://specifications.freedesktop.org/desktop-entry/latest/ */
#define _POSIX_C_SOURCE 200809L
#include "desktop_entry.h"
#include "application_activation.h"
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static int copy(char *dst,size_t cap,const char *src) {
    size_t n=strlen(src);
    if(n>=cap)return -1;
    memcpy(dst,src,n+1);return 0;
}
static char *trim(char *s) {
    while(*s && isspace((unsigned char)*s))s++;
    size_t n=strlen(s);
    while(n && isspace((unsigned char)s[n-1]))s[--n]=0;
    return s;
}
/* General string escaping is undone before Exec's quoting is processed. */
static int decode(const char *s,char *out,size_t cap) {
    size_t n=0;
    while(*s) {
        unsigned char c=(unsigned char)*s++;
        if(c=='\\') {
            c=(unsigned char)*s++;
            switch(c) {
            case 's':c=' ';break;case 'n':c='\n';break;case 't':c='\t';break;
            case 'r':c='\r';break;case '\\':c='\\';break;
            default:return -1;
            }
        }
        if(n+1>=cap)return -1;
        out[n++]=(char)c;
    }
    out[n]=0;return 0;
}
static int list_has(const char *list,const char *word,char sep) {
    size_t n=strlen(word);
    for(const char *p=list;*p;) {
        const char *end=strchr(p,sep);
        size_t len=end?(size_t)(end-p):strlen(p);
        if(len==n && !memcmp(p,word,n))return 1;
        if(!end)break;
        p=end+1;
    }
    return 0;
}
static int desktop_match(const char *list,const char *desktops) {
    if(!desktops)return 0;
    for(const char *p=desktops;*p;) {
        const char *end=strchr(p,':');size_t n=end?(size_t)(end-p):strlen(p);
        if(n && n<KD_NAME) {char word[KD_NAME];memcpy(word,p,n);word[n]=0;
            if(list_has(list,word,';'))return 1;}
        if(!end)break;
        p=end+1;
    }
    return 0;
}
static int locale_rank(const char *key,const char *locale) {
    if(!strcmp(key,"Name"))return 1;
    if(strncmp(key,"Name[",5) || !locale || !*locale)return 0;
    size_t n=strlen(key);if(n<7 || key[n-1]!=']' || n-6>=128)return 0;
    char loc[128],lang[128],base[128];memcpy(loc,key+5,n-6);loc[n-6]=0;
    if(copy(base,sizeof base,locale)<0)return 0;
    char *dot=strchr(base,'.');
    if(dot) {
        char *mod=strchr(dot,'@');
        if(mod)memmove(dot,mod,strlen(mod)+1);else *dot=0;
    }
    if(!strcmp(loc,base))return 4;
    if(copy(lang,sizeof lang,base)<0)return 0;
    char *mod=strchr(lang,'@');
    if(mod) {*mod=0;if(!strcmp(loc,lang))return 3;}
    char *territory=strchr(lang,'_');
    if(territory) {
        if(mod && !strchr(loc,'_')) {
            char candidate[128];size_t a=(size_t)(territory-lang);
            if(a+strlen(mod+1)+2<sizeof candidate) {
                memcpy(candidate,lang,a);candidate[a]='@';strcpy(candidate+a+1,mod+1);
                if(!strcmp(loc,candidate))return 2;
            }
        }
        *territory=0;
    }
    return !strcmp(loc,lang)?2:0;
}
static int truth(const char *s){return !strcmp(s,"true");}
int kd_entry_read(struct kd_entry *e,const char *path,const char *id,
                  const char *locale,const char *desktops) {
    if(!e || !path || !id)return -1;
    memset(e,0,sizeof *e);
    if(copy(e->path,sizeof e->path,path)<0 || copy(e->id,sizeof e->id,id)<0)return -1;
    FILE *f=fopen(path,"r");if(!f)return -1;
    char line[8192],type[64]="",only[1024]="",notin[1024]="";
    int group=0,seen=0,rank=0,bad=0;
    while(fgets(line,sizeof line,f)) {
        size_t len=strlen(line);
        if(len==sizeof line-1 && line[len-1]!='\n') {bad=1;break;}
        char *s=trim(line);
        if(!*s || *s=='#')continue;
        if(*s=='[') {
            if(!strcmp(s,"[Desktop Entry]")) {if(seen++){bad=1;break;}group=1;}
            else group=0;
            continue;
        }
        if(!group)continue;
        char *eq=strchr(s,'=');if(!eq){bad=1;break;}
        *eq++=0;char *key=trim(s),*val=trim(eq);
        int r=locale_rank(key,locale);
        if(r) {if(r>rank) {if(decode(val,e->name,sizeof e->name)<0){bad=1;break;}rank=r;}continue;}
        char *dst=NULL;size_t cap=0;
#define KEY(k,field) if(!strcmp(key,k)){dst=field;cap=sizeof(field);}
        KEY("Type",type)
        else KEY("Exec",e->exec)
        else KEY("Icon",e->icon)
        else KEY("Path",e->directory)
        else KEY("TryExec",e->try_exec)
        else KEY("OnlyShowIn",only)
        else KEY("NotShowIn",notin)
        else if(!strcmp(key,"Hidden"))e->hidden=truth(val);
        else if(!strcmp(key,"NoDisplay"))e->visible=truth(val)?-1:e->visible;
        else if(!strcmp(key,"Terminal"))e->terminal=truth(val);
        else if(!strcmp(key,"DBusActivatable"))e->dbus_activatable=truth(val);
#undef KEY
        if(dst && decode(val,dst,cap)<0){bad=1;break;}
    }
    if(ferror(f))bad=1;
    fclose(f);
    if(bad || !seen)return -1;
    /* Hidden entries still shadow lower-priority entries. */
    if(e->hidden)return 0;
    if(strcmp(type,"Application") || !e->name[0] || (!e->exec[0] && !e->dbus_activatable))return -1;
    e->visible=e->visible!=-1 && (!only[0] || desktop_match(only,desktops)) &&
               (!notin[0] || !desktop_match(notin,desktops));
    return 0;
}
static int append(struct kd_argv *a,const char *s,size_t n,int newarg) {
    if(newarg) {
        if(a->count>=KD_ARGS || a->used>=sizeof a->data)return -1;
        a->v[a->count++]=a->data+a->used;a->v[a->count]=NULL;
    } else if(a->used) a->used--; /* replace the previous terminator */
    if(n>=sizeof a->data-a->used)return -1;
    memcpy(a->data+a->used,s,n);a->used+=n;a->data[a->used++]=0;
    return 0;
}
static int add(struct kd_argv *a,const char *s){return append(a,s,strlen(s),1);}
static int field(struct kd_argv *a,char code,const struct kd_entry *e,
                 const char *const *files,const char *const *uris,int *multi) {
    const char *const *list=code=='f'||code=='F'?files:uris;
    if(code=='F' || code=='U')*multi=1;
    if(code=='f'||code=='F'||code=='u'||code=='U') {
        if(!list)return 0;
        for(size_t i=0;list[i] && (*multi || i==0);i++)if(add(a,list[i])<0)return -1;
        return 0;
    }
    if(code=='i') {
        *multi=1;
        if(e->icon[0] && (add(a,"--icon")<0 || add(a,e->icon)<0))return -1;
        return 0;
    }
    return -1;
}
int kd_entry_argv(const struct kd_entry *e,const char *const *files,
                  const char *const *uris,struct kd_argv *a) {
    if(!e || !a || !e->exec[0])return -1;
    memset(a,0,sizeof *a);
    const char *p=e->exec;int file_code=0;
    while(*p) {
        while(*p==' ' || *p=='\t')p++;
        if(!*p)break;
        char token[KD_EXEC];size_t n=0;int quoted=0,anyquote=0,started=0;
        while(*p && (quoted || (*p!=' ' && *p!='\t'))) {
            char c=*p++;
            if(c=='"') {quoted=!quoted;anyquote=1;started=1;continue;}
            if(c=='\\') {
                if(!quoted || !*p || !strchr("\"`$\\",*p))return -1;
                c=*p++;
            } else if(!quoted && strchr("'<>~|&;$*?#()`",c))return -1;
            if(n+1>=sizeof token)return -1;
            token[n++]=c;started=1;
        }
        if(quoted || !started)return -1;
        token[n]=0;
        /* Multi-argument field codes must occupy an entire argument. */
        if(n==2 && token[0]=='%' && strchr("fFuUi",token[1])) {
            if(anyquote || !a->count)return -1;
            if(token[1]!='i' && ++file_code>1)return -1;
            int multi=0;
            if(field(a,token[1],e,files,uris,&multi)<0)return -1;
            continue;
        }
        char expanded[KD_ARG_BYTES];size_t w=0;
        for(size_t i=0;i<n;i++) {
            char c=token[i];
            if(c=='%') {
                if(++i>=n)return -1;
                char code=token[i];const char *v=NULL;
                if(code=='%')c='%';
                else {
                    if(anyquote || !a->count)return -1;
                    if(code=='c')v=e->name;
                    else if(code=='k')v=e->path;
                    else return -1;
                }
                if(v) {
                    size_t len=strlen(v);if(len>=sizeof expanded-w)return -1;
                    memcpy(expanded+w,v,len);w+=len;continue;
                }
            }
            if(w+1>=sizeof expanded)return -1;
            expanded[w++]=c;
        }
        expanded[w]=0;
        if(!a->count && (!w || strchr(expanded,'=')))return -1;
        if(add(a,expanded)<0)return -1;
    }
    return a->count?0:-1;
}
static int executable(const char *s) {
    if(!s || !*s)return 0;
    if(strchr(s,'/'))return access(s,X_OK)==0;
    const char *path=getenv("PATH");if(!path)path="/bin:/usr/bin";
    for(const char *p=path;;) {
        const char *end=strchr(p,':');size_t n=end?(size_t)(end-p):strlen(p);
        char buf[KD_PATH];size_t len=strlen(s);
        if(n+len+2<=sizeof buf) {
            if(n)memcpy(buf,p,n);
            else {buf[0]='.';n=1;}
            buf[n]='/';memcpy(buf+n+1,s,len+1);
            if(access(buf,X_OK)==0)return 1;
        }
        if(!end)break;
        p=end+1;
    }
    return 0;
}
int kd_entry_available(const struct kd_entry *e) {
    return e && !e->hidden && e->visible && (!e->try_exec[0] || executable(e->try_exec));
}
static int remember(struct kd_catalog *c,const struct kd_entry *e) {
    for(size_t i=0;i<c->count;i++)if(!strcmp(c->entries[i].id,e->id))return 0;
    if(c->count>=512)return -1;
    if(c->count==c->capacity) {
        size_t cap=c->capacity?c->capacity*2:16;
        void *p=realloc(c->entries,cap*sizeof *c->entries);if(!p)return -1;
        c->entries=p;c->capacity=cap;
    }
    c->entries[c->count++]=*e;return 0;
}
/* IDs are relative paths with slashes replaced by hyphens. Never follow
 * directory symlinks, which could create cycles. */
static int scan(struct kd_catalog *c,const char *root,const char *rel,int depth,
                const char *locale,const char *desktops) {
    char dir[KD_PATH];int n=snprintf(dir,sizeof dir,"%s%s%s",root,*rel?"/":"",rel);
    if(n<0 || (size_t)n>=sizeof dir)return 0;
    DIR *d=opendir(dir);if(!d)return errno==ENOENT?0:-1;
    int rc=0;struct dirent *item;
    while((item=readdir(d))) {
        if(!strcmp(item->d_name,".") || !strcmp(item->d_name,".."))continue;
        char sub[KD_PATH],path[KD_PATH];
        n=snprintf(sub,sizeof sub,"%s%s%s",rel,*rel?"/":"",item->d_name);
        if(n<0 || (size_t)n>=sizeof sub)continue;
        n=snprintf(path,sizeof path,"%s/%s",root,sub);
        if(n<0 || (size_t)n>=sizeof path)continue;
        struct stat st;if(lstat(path,&st)<0)continue;
        if(S_ISDIR(st.st_mode)) {
            if(depth<4 && scan(c,root,sub,depth+1,locale,desktops)<0){rc=-1;break;}
        } else if(S_ISREG(st.st_mode)) {
            size_t len=strlen(sub);if(len<8 || strcmp(sub+len-8,".desktop"))continue;
            for(char *p=sub;*p;p++)if(*p=='/')*p='-';
            struct kd_entry e;
            if(kd_entry_read(&e,path,sub,locale,desktops)==0 && remember(c,&e)<0){rc=-1;break;}
        }
    }
    closedir(d);return rc;
}
static int scan_base(struct kd_catalog *c,const char *base,const char *locale,const char *desktops) {
    if(!base || *base!='/')return 0;
    char path[KD_PATH];int n=snprintf(path,sizeof path,"%s/applications",base);
    if(n<0 || (size_t)n>=sizeof path)return 0;
    return scan(c,path,"",0,locale,desktops);
}
static int order(const void *a,const void *b) {
    const struct kd_entry *x=a,*y=b;int n=strcmp(x->name,y->name);
    return n?n:strcmp(x->id,y->id);
}
static int catalog_load(struct kd_catalog *c,const char *home,const char *dirs,
                        const char *locale,const char *desktops,int all) {
    if(!c)return -1;
    struct kd_catalog next={0};
    if(scan_base(&next,home,locale,desktops)<0)goto fail;
    if(!dirs || !*dirs)dirs="/usr/local/share:/usr/share";
    for(const char *p=dirs;*p;) {
        const char *end=strchr(p,':');size_t n=end?(size_t)(end-p):strlen(p);
        if(n && n<KD_PATH) {char base[KD_PATH];memcpy(base,p,n);base[n]=0;
            if(scan_base(&next,base,locale,desktops)<0)goto fail;}
        if(!end)break;
        p=end+1;
    }
    size_t count=0;
    for(size_t i=0;i<next.count;i++) {
        const struct kd_entry *e=&next.entries[i];
        int available=all?(!e->hidden && (!e->try_exec[0] || executable(e->try_exec))):
                           kd_entry_available(e);
        if(!available)continue;
        if(count!=i)next.entries[count]=next.entries[i];
        count++;
    }
    next.count=count;
    if(count>1)qsort(next.entries,count,sizeof *next.entries,order);
    kd_catalog_free(c);*c=next;return 0;
fail:
    kd_catalog_free(&next);return -1;
}
int kd_catalog_load(struct kd_catalog *c,const char *home,const char *dirs,
                    const char *locale,const char *desktops) {
    return catalog_load(c,home,dirs,locale,desktops,0);
}
int kd_catalog_load_all(struct kd_catalog *c,const char *home,const char *dirs,
                        const char *locale,const char *desktops) {
    return catalog_load(c,home,dirs,locale,desktops,1);
}
void kd_catalog_free(struct kd_catalog *c) {
    if(c){free(c->entries);memset(c,0,sizeof *c);}
}
int kd_entry_launch(const struct kd_entry *e,const char *const *files,
                    const char *const *uris,const char *terminal) {
    struct kd_argv a;
    int have_exec=e && kd_entry_argv(e,files,uris,&a)==0 &&
                  (!e->terminal || (terminal && *terminal));
    if(!e || (!have_exec && !e->dbus_activatable)) {
        errno=EINVAL;return -1;
    }
    int pid=fork();
    if(pid!=0)return pid;
    if(e->dbus_activatable) {
        const char *id=strrchr(e->id,'/');
        if(kd_dbus_activate(id?id+1:e->id,files,uris)==0)_exit(0);
    }
    if(!have_exec)_exit(127);
    if(e->directory[0] && chdir(e->directory)<0)_exit(126);
    if(e->terminal) {
        char *args[KD_ARGS+4];args[0]=(char *)terminal;args[1]="--";
        for(size_t i=0;i<=a.count;i++)args[i+2]=a.v[i];
        execv(terminal,args);
    } else execvp(a.v[0],a.v);
    _exit(127);
}
