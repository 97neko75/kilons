/* Command lookup and builtin administration for pksh. */
#include "shell.h"
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <sys/times.h>
#include <sys/resource.h>
#include <signal.h>

struct sh_commands {
    struct sh_commands *next;
    char *name,*path,*search;
    unsigned long hits;
};

static const char *search_path(struct shell *sh)
{
    const char *p=sh_value(sh,"PATH");
    return p?p:"/bin:/usr/bin";
}
static struct sh_commands **lookup(struct shell *sh,const char *name)
{
    struct sh_commands **p=&sh->commands;
    while(*p && strcmp((*p)->name,name))p=&(*p)->next;
    return p;
}
static void remove_entry(struct sh_commands **p)
{
    struct sh_commands *v=*p;
    *p=v->next;free(v->name);free(v->path);free(v->search);free(v);
}
void sh_command_cleanup(struct shell *sh)
{
    while(sh->commands)remove_entry(&sh->commands);
}
static int remember(struct shell *sh,const char *name,const char *path,unsigned long hits)
{
    char *a=strdup(name),*b=strdup(path),*c=strdup(search_path(sh));
    if(!a || !b || !c){free(a);free(b);free(c);return -1;}
    struct sh_commands **slot=lookup(sh,name),*entry=*slot;
    if(!entry) {
        entry=calloc(1,sizeof *entry);
        if(!entry){free(a);free(b);free(c);return -1;}
        *slot=entry;
    } else {free(entry->name);free(entry->path);free(entry->search);}
    entry->name=a;entry->path=b;entry->search=c;entry->hits=hits;
    return 0;
}
static int executable(const char *path)
{
    struct stat st;
    return !stat(path,&st) && S_ISREG(st.st_mode) && !access(path,X_OK);
}
const char *sh_resolve_command(struct shell *sh,const char *name,char *buf,size_t cap,int cache)
{
    if(!name || !*name || !cap)return NULL;
    if(strchr(name,'/'))return executable(name)?name:NULL;
    const char *path=search_path(sh);
    struct sh_commands **slot=lookup(sh,name),*entry=*slot;
    if(entry && strcmp(entry->search,path)) {remove_entry(slot);entry=NULL;}
    if(entry) {
        /* Explicit hash -p entries may point at a file not yet created. */
        if(cache && entry->hits<ULONG_MAX)entry->hits++;
        return entry->path;
    }
    for(const char *p=path;;) {
        size_t len=strcspn(p,":");
        int n=snprintf(buf,cap,"%.*s%s%s",(int)len,p,len?"/":"",name);
        if(n>=0 && (size_t)n<cap && executable(buf)) {
            if(cache && !remember(sh,name,buf,1))return (*lookup(sh,name))->path;
            return buf;
        }
        if(!p[len])break;
        p+=len+1;
    }
    return NULL;
}
static int valid_name(const char *s)
{
    if(!*s || strchr(s,'/'))return 0;
    for(;*s;s++)if(*s==' ' || *s=='\t' || *s=='\n')return 0;
    return 1;
}
static int quoted(const char *s)
{
    char *args[]={"printf","%q",(char *)s,NULL};
    return sh_printf(3,args);
}
static int hash_builtin(struct shell *sh,int n,char **v)
{
    int reset=0,del=0,show=0,list=0,i=1;
    const char *path=NULL;
    for(;i<n && v[i][0]=='-' && v[i][1];i++) {
        if(!strcmp(v[i],"--")){i++;break;}
        for(const char *p=v[i]+1;*p;p++) {
            if(*p=='r')reset=1;
            else if(*p=='d')del=1;
            else if(*p=='t')show=1;
            else if(*p=='l')list=1;
            else if(*p=='p' && !p[1] && i+1<n){path=v[++i];break;}
            else return 2;
        }
    }
    if((reset && (del || show || path || i<n)) || (del && (show || path)) ||
       (show && path) || (path && n-i!=1))return 2;
    if(reset){sh_command_cleanup(sh);return 0;}
    if(i==n) {
        if(del || show || path)return 2;
        if(!sh->commands && !list)return dprintf(1,"hash: hash table empty\n")<0;
        if(!list && dprintf(1,"hits\tcommand\n")<0)return 1;
        for(struct sh_commands *e=sh->commands;e;e=e->next) {
            if(list) {
                if(dprintf(1,"builtin hash -p ")<0 || quoted(e->path) ||
                   dprintf(1," ")<0 || quoted(e->name) || dprintf(1,"\n")<0)return 1;
            } else if(dprintf(1,"%4lu\t%s\n",e->hits,e->path)<0)return 1;
        }
        return 0;
    }
    int rc=0,first=i;
    for(;i<n;i++) {
        const char *name=v[i];struct sh_commands **slot=lookup(sh,name);
        if(!valid_name(name)){rc=1;continue;}
        if(del || show) {
            if(*slot && strcmp((*slot)->search,search_path(sh)))remove_entry(slot);
            if(!*slot){dprintf(2,"hash: %s: not found\n",name);rc=1;continue;}
            if(del)remove_entry(slot);
            else if(n-first>1) {
                if(dprintf(1,"%s\t",name)<0 || dprintf(1,"%s\n",(*slot)->path)<0)rc=1;
            } else if(dprintf(1,"%s\n",(*slot)->path)<0)rc=1;
        } else if(path) {
            if(remember(sh,name,path,0)<0)rc=1;
        } else {
            char buf[PATH_MAX];
            const char *found=sh_resolve_command(sh,name,buf,sizeof buf,1);
            if(!found){dprintf(2,"hash: %s: not found\n",name);rc=1;}
        }
    }
    return rc;
}
static int enable_builtin(struct shell *sh,int n,char **v)
{
    int disable=0,all=0,print=0,i=1;
    for(;i<n && v[i][0]=='-' && v[i][1];i++) {
        if(!strcmp(v[i],"--")){i++;break;}
        for(const char *p=v[i]+1;*p;p++) {
            if(*p=='n')disable=1;
            else if(*p=='a')all=1;
            else if(*p=='p')print=1;
            else return 2;
        }
    }
    if(i==n || print || all) {
        if(i!=n && (print || all))return 2;
        for(unsigned j=0;;j++) {
            const char *name=sh_builtin_at(j);
            if(!name)break;
            int on=sh_builtin_enabled(sh,name);
            if(!all && on==disable)continue;
            if(dprintf(1,on?"enable %s\n":"enable -n %s\n",name)<0)return 1;
        }
        return 0;
    }
    int rc=0;
    for(;i<n;i++) {
        int index=sh_builtin_index(v[i]);
        if(index<0 || index>=64){dprintf(2,"enable: %s: not a shell builtin\n",v[i]);rc=1;continue;}
        uint64_t bit=UINT64_C(1)<<index;
        if(disable)sh->disabled_builtins|=bit;else sh->disabled_builtins&=~bit;
    }
    return rc;
}
int sh_command_enabled(struct shell *sh,const char *name)
{
    if(!strcmp(name,"builtin"))return sh_builtin_enabled(sh,name);
    return sh_builtin_enabled(sh,name);
}
static const struct {const char *name;int number;} signals[]={
    {"EXIT",0},
#define SIG_NAME(x) {#x,SIG##x}
    SIG_NAME(HUP),SIG_NAME(INT),SIG_NAME(QUIT),SIG_NAME(ILL),SIG_NAME(TRAP),
    SIG_NAME(ABRT),SIG_NAME(BUS),SIG_NAME(FPE),SIG_NAME(KILL),SIG_NAME(USR1),
    SIG_NAME(SEGV),SIG_NAME(USR2),SIG_NAME(PIPE),SIG_NAME(ALRM),SIG_NAME(TERM),
    SIG_NAME(CHLD),SIG_NAME(CONT),SIG_NAME(STOP),SIG_NAME(TSTP),SIG_NAME(TTIN),
    SIG_NAME(TTOU),SIG_NAME(URG),SIG_NAME(XCPU),SIG_NAME(XFSZ),SIG_NAME(VTALRM),
    SIG_NAME(PROF),SIG_NAME(WINCH),SIG_NAME(POLL),SIG_NAME(SYS),
#undef SIG_NAME
    {NULL,-1}};
static int signal_number(const char *s)
{
    if(!strncmp(s,"SIG",3))s+=3;
    char *end;errno=0;
    long n=strtol(s,&end,10);
    if(*s && !*end && !errno && n>=0 && n<=127) {
        for(unsigned i=0;signals[i].name;i++)if(signals[i].number==n)return (int)n;
        return -1;
    }
    for(unsigned i=0;signals[i].name;i++)if(!strcmp(s,signals[i].name))return signals[i].number;
    return -1;
}
static int kill_builtin(struct shell *sh,int n,char **v)
{
    int i=1,sig=SIGTERM;
    if(i<n && !strcmp(v[i],"-l")) {
        if(++i==n) {
            int first=1;
            for(unsigned j=0;signals[j].name;j++) {
                if(dprintf(1,first?"%s":" %s",signals[j].name)<0)return 1;
                first=0;
            }
            return dprintf(1,"\n")<0;
        }
        int rc=0;
        for(;i<n;i++) {
            const char *arg=v[i];char *end;long num=strtol(arg,&end,10);
            int numeric=*arg && !*end;
            int value=signal_number(arg);
            if(numeric) {
                if(num>128)num-=128;
                value=num>=0 && num<=127?(int)num:-1;
            }
            if(value<0){rc=1;continue;}
            const char *name=NULL;
            for(unsigned j=0;signals[j].name;j++)if(signals[j].number==value)name=signals[j].name;
            if(!name){rc=1;continue;}
            if(numeric)dprintf(1,"%s\n",name);else dprintf(1,"%d\n",value);
        }
        return rc;
    }
    if(i<n && !strcmp(v[i],"-s")) {
        if(++i==n)return 2;
        sig=signal_number(v[i++]);
    } else if(i<n && v[i][0]=='-' && v[i][1] && strcmp(v[i],"--"))
        sig=signal_number(v[i++]+1);
    if(i<n && !strcmp(v[i],"--"))i++;
    if(i==n || sig<0)return 2;
    int rc=0;
    for(;i<n;i++) {
        const char *arg=v[i];pid_t pid;
        if(*arg=='%') {
            pid_t group=sh_job_group(sh,arg);
            if(group<0){dprintf(2,"kill: %s: no such job\n",arg);rc=1;continue;}
            pid=-group;
        } else {
            char *end;errno=0;long value=strtol(arg,&end,10);
            if(errno || end==arg || *end || value<INT_MIN || value>INT_MAX){rc=1;continue;}
            pid=(pid_t)value;
        }
        if(kill(pid,sig)<0){dprintf(2,"kill: %s: %s\n",arg,strerror(errno));rc=1;}
    }
    return rc;
}
static int limit_builtin(int n,char **v)
{
    int resource=RLIMIT_FSIZE,soft=0,hard=0,all=0,selected=0,i=1;
    for(;i<n && v[i][0]=='-' && v[i][1];i++) {
        if(!strcmp(v[i],"--")){i++;break;}
        for(const char *p=v[i]+1;*p;p++)switch(*p) {
        case 'S':soft=1;break;case 'H':hard=1;break;case 'a':all=1;break;
        case 'f':resource=RLIMIT_FSIZE;selected++;break;
        case 'n':resource=RLIMIT_NOFILE;selected++;break;
        default:return 2;
        }
    }
    if(selected>1 || (all && i<n) || n-i>1)return 2;
    if(all) {
        struct rlimit f,d;
        if(getrlimit(RLIMIT_FSIZE,&f)<0 || getrlimit(RLIMIT_NOFILE,&d)<0)return 1;
        char fb[32],db[32];
        if((hard?f.rlim_max:f.rlim_cur)==RLIM_INFINITY)strcpy(fb,"unlimited");
        else snprintf(fb,sizeof fb,"%lu",(unsigned long)((hard?f.rlim_max:f.rlim_cur)/1024));
        if((hard?d.rlim_max:d.rlim_cur)==RLIM_INFINITY)strcpy(db,"unlimited");
        else snprintf(db,sizeof db,"%lu",(unsigned long)(hard?d.rlim_max:d.rlim_cur));
        return dprintf(1,"file size (blocks, -f) %s\nopen files (-n) %s\n",fb,db)<0;
    }
    struct rlimit r;
    if(getrlimit(resource,&r)<0)return 1;
    if(i==n) {
        rlim_t val=hard && !soft?r.rlim_max:r.rlim_cur;
        if(val==RLIM_INFINITY)return dprintf(1,"unlimited\n")<0;
        if(resource==RLIMIT_FSIZE)val/=1024;
        return dprintf(1,"%lu\n",(unsigned long)val)<0;
    }
    rlim_t val;
    if(!strcmp(v[i],"unlimited"))val=RLIM_INFINITY;
    else {
        char *end;errno=0;unsigned long number=strtoul(v[i],&end,10);
        if(errno || end==v[i] || *end || *v[i]=='-')return 2;
        if(resource==RLIMIT_FSIZE && number>ULONG_MAX/1024)return 2;
        val=resource==RLIMIT_FSIZE?number*1024:number;
    }
    if(soft || (!soft && !hard))r.rlim_cur=val;
    if(hard || (!soft && !hard))r.rlim_max=val;
    if(hard && !soft && r.rlim_cur>r.rlim_max)r.rlim_cur=r.rlim_max;
    if(setrlimit(resource,&r)<0){dprintf(2,"ulimit: %s\n",strerror(errno));return 1;}
    return 0;
}
int sh_command_builtin(struct shell *sh,int n,char **v)
{
    if(!strcmp(v[0],"kill"))return kill_builtin(sh,n,v);
    if(!strcmp(v[0],"ulimit"))return limit_builtin(n,v);
    if(!strcmp(v[0],"hash"))return hash_builtin(sh,n,v);
    if(!strcmp(v[0],"enable"))return enable_builtin(sh,n,v);
    if(!strcmp(v[0],"builtin")) {
        if(n==1)return 0;
        int i=1;if(!strcmp(v[i],"--"))i++;
        if(i==n)return 0;
        if(!sh_builtin_enabled(sh,v[i])){dprintf(2,"builtin: %s: not a shell builtin\n",v[i]);return 1;}
        /* The dispatcher includes command and exec, which need the normal
         * simple-command execution path. */
        if(!strcmp(v[i],"command") || !strcmp(v[i],"exec")) {
            dprintf(2,"builtin: %s: use command or exec directly\n",v[i]);return 1;
        }
        int rc=sh_invoke_builtin(sh,n-i,v+i);
        return rc<0?1:rc;
    }
    if(!strcmp(v[0],"times")) {
        if(n!=1)return 2;
        struct tms t;
        if(times(&t)==(clock_t)-1)return 1;
        clock_t ticks[]={t.tms_utime,t.tms_stime,t.tms_cutime,t.tms_cstime};
        long hz=sysconf(_SC_CLK_TCK);
        if(hz<=0)hz=100;
        for(unsigned i=0;i<4;i+=2) {
            for(unsigned j=i;j<i+2;j++) {
                long ms=(long)((ticks[j]%hz)*1000/hz);
                if(dprintf(1,"%ldm%ld.%03lds",(long)(ticks[j]/hz/60),
                           (long)(ticks[j]/hz%60),ms)<0)return 1;
                if(dprintf(1,j==i?" ":"\n")<0)return 1;
            }
        }
        return 0;
    }
    return -1;
}
