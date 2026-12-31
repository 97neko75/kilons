#include "common.h"
#include <dirent.h>
#include <fnmatch.h>
#include <sys/wait.h>
#include <time.h>
#include <signal.h>

enum op {TRUE,NAME,INAME,PATH,TYPE,SIZE,MTIME,PERM,USER,GROUP,PRINT,PRINT0,PRUNE,EXEC,NOT,AND,OR};
struct node {enum op op;const char *arg;long value;int left,right,start,end;};
static struct node *nodes;
static int used,capacity,pos,argc_,bad,action,failed,pruned;
static char **args;
static unsigned long mindepth=0,maxdepth=256;
static time_t now;
static int add(enum op op,int a,int b)
{
    if(used==capacity){int cap=capacity?capacity*2:32;
        if(cap<capacity || cap>65536){bad=1;return 0;}
        void *p=realloc(nodes,(size_t)cap*sizeof *nodes);if(!p){bad=1;return 0;}
        nodes=p;capacity=cap;
    }
    int i=used++;nodes[i]=(struct node){.op=op,.left=a,.right=b};return i;
}
static int expression(void);
static int primary(void)
{
    if(pos>=argc_){bad=1;return 0;}
    char *s=args[pos++];
    if(!strcmp(s,"!") || !strcmp(s,"-not"))return add(NOT,primary(),0);
    if(!strcmp(s,"(")){
        int a=expression();
        if(pos>=argc_ || strcmp(args[pos++],")"))bad=1;
        return a;
    }
    enum op op;int takes=0;
    if(!strcmp(s,"-name"))op=NAME,takes=1;
    else if(!strcmp(s,"-iname"))op=INAME,takes=1;
    else if(!strcmp(s,"-path") || !strcmp(s,"-wholename"))op=PATH,takes=1;
    else if(!strcmp(s,"-type"))op=TYPE,takes=1;
    else if(!strcmp(s,"-size"))op=SIZE,takes=1;
    else if(!strcmp(s,"-mtime"))op=MTIME,takes=1;
    else if(!strcmp(s,"-perm"))op=PERM,takes=1;
    else if(!strcmp(s,"-uid"))op=USER,takes=1;
    else if(!strcmp(s,"-gid"))op=GROUP,takes=1;
    else if(!strcmp(s,"-print"))op=PRINT,action=1;
    else if(!strcmp(s,"-print0"))op=PRINT0,action=1;
    else if(!strcmp(s,"-prune"))op=PRUNE,action=1;
    else if(!strcmp(s,"-exec"))op=EXEC,action=1;
    else {bad=1;return 0;}
    int i=add(op,0,0);if(bad)return 0;
    if(takes){
        if(pos>=argc_){bad=1;return i;}
        nodes[i].arg=args[pos++];
        if(op==TYPE && (strlen(nodes[i].arg)!=1 || !strchr("fdlpbcs",*nodes[i].arg)))bad=1;
        if(op==SIZE || op==MTIME || op==PERM || op==USER || op==GROUP){
            const char *p=nodes[i].arg;
            if(op==PERM && (*p=='-' || *p=='/'))p++;
            else if(*p=='+' || *p=='-')p++;
            if(!isdigit((unsigned char)*p)){bad=1;return i;}
            char *end;errno=0;long v=strtol(p,&end,op==PERM?8:10);
            if(errno || v<0 || (*end && !(op==SIZE && !end[1] && strchr("cbwkMG",*end))))bad=1;
            nodes[i].value=v;
        }
    }else if(op==EXEC){
        nodes[i].start=pos;
        while(pos<argc_ && strcmp(args[pos],";"))pos++;
        nodes[i].end=pos;
        if(pos==argc_ || pos==nodes[i].start)bad=1;else pos++;
    }
    return i;
}
static int conjunction(void)
{
    int a=primary();
    while(!bad && pos<argc_ && strcmp(args[pos],")") && strcmp(args[pos],"-o") && strcmp(args[pos],"-or")){
        if(!strcmp(args[pos],"-a") || !strcmp(args[pos],"-and"))pos++;
        int b=primary();a=add(AND,a,b);
    }
    return a;
}
static int expression(void)
{
    int a=conjunction();
    while(!bad && pos<argc_ && (!strcmp(args[pos],"-o") || !strcmp(args[pos],"-or"))){
        pos++;int b=conjunction();a=add(OR,a,b);
    }
    return a;
}
static int compare_number(long actual,long value,char prefix)
{return prefix=='+'?actual>value:prefix=='-'?actual<value:actual==value;}
static int insensitive(const char *pattern,const char *name)
{
    size_t a=strlen(pattern),b=strlen(name);
    char *x=malloc(a+1),*y=malloc(b+1);
    if(!x || !y){free(x);free(y);failed=1;return 0;}
    for(size_t i=0;i<=a;i++)x[i]=(char)tolower((unsigned char)pattern[i]);
    for(size_t i=0;i<=b;i++)y[i]=(char)tolower((unsigned char)name[i]);
    int ok=!fnmatch(x,y,0);free(x);free(y);return ok;
}
static int run_exec(const struct node *n,const char *path)
{
    size_t count=(size_t)(n->end-n->start);
    char **v=calloc(count+1,sizeof *v);if(!v){failed=1;return 0;}
    for(size_t i=0;i<count;i++)
        v[i]=!strcmp(args[n->start+(int)i],"{}")?(char *)path:args[n->start+(int)i];
    pid_t pid=fork();int status=0;
    if(!pid){execvp(v[0],v);perror(v[0]);_exit(127);}
    if(pid<0){failed|=complain("find fork");free(v);return 0;}
    while(waitpid(pid,&status,0)<0){if(errno==EINTR)continue;failed|=complain("find wait");free(v);return 0;}
    free(v);return WIFEXITED(status) && WEXITSTATUS(status)==0;
}
static int evaluate(int i,const char *path,const char *base,const struct stat *st)
{
    const struct node *n=&nodes[i];const char *a=n->arg;
    switch(n->op){
    case TRUE:return 1;
    case AND:return evaluate(n->left,path,base,st) && evaluate(n->right,path,base,st);
    case OR:return evaluate(n->left,path,base,st) || evaluate(n->right,path,base,st);
    case NOT:return !evaluate(n->left,path,base,st);
    case NAME:return !fnmatch(a,base,0);
    case INAME:return insensitive(a,base);
    case PATH:return !fnmatch(a,path,0);
    case TYPE:
        return (*a=='f' && S_ISREG(st->st_mode)) || (*a=='d' && S_ISDIR(st->st_mode)) ||
            (*a=='l' && S_ISLNK(st->st_mode)) || (*a=='p' && S_ISFIFO(st->st_mode)) ||
            (*a=='b' && S_ISBLK(st->st_mode)) || (*a=='c' && S_ISCHR(st->st_mode)) ||
            (*a=='s' && S_ISSOCK(st->st_mode));
    case SIZE:{
        const char *p=a+(*a=='+' || *a=='-');while(isdigit((unsigned char)*p))p++;
        unsigned long long unit=*p=='c'?1:*p=='w'?2:*p=='k'?1024:*p=='M'?1048576:*p=='G'?1073741824:512;
        unsigned long long size=st->st_size<0?0:(unsigned long long)st->st_size;
        unsigned long long units=size/unit+(size%unit!=0);
        return compare_number((long)units,n->value,*a);
    }
    case MTIME:{long days=(long)(now-st->st_mtime)/86400;return compare_number(days,n->value,*a);}
    case PERM:{unsigned mode=st->st_mode&07777,v=(unsigned)n->value;
        return *a=='-'?(mode&v)==v:*a=='/'?!!(mode&v):mode==v;}
    case USER:return compare_number((long)st->st_uid,n->value,*a);
    case GROUP:return compare_number((long)st->st_gid,n->value,*a);
    case PRINT:case PRINT0:
        if(fputs(path,stdout)<0 || putchar(n->op==PRINT?'\n':0)==EOF)failed=1;
        return 1;
    case PRUNE:pruned=1;return 1;
    case EXEC:return run_exec(n,path);
    }
    return 0;
}
static void walk(const char *path,unsigned long depth,int root)
{
    struct stat st;if(lstat(path,&st)<0){failed|=complain(path);return;}
    size_t len=strlen(path);while(len>1 && path[len-1]=='/')len--;
    const char *base=path+len;while(base>path && base[-1]!='/')base--;
    char name[PATH_MAX];size_t n=(len==1 && *path=='/')?1:(size_t)(path+len-base);
    if(len==1 && *path=='/')base="/";
    if(n>=sizeof name){failed=1;return;}
    memcpy(name,base,n);name[n]=0;
    pruned=0;
    if(depth>=mindepth){
        int ok=evaluate(root,path,name,&st);
        if(ok && !action && (fputs(path,stdout)<0 || putchar('\n')==EOF))failed=1;
    }
    if(pruned || !S_ISDIR(st.st_mode) || depth>=maxdepth)return;
    DIR *d=opendir(path);if(!d){failed|=complain(path);return;}
    for(;;){
        errno=0;struct dirent *e=readdir(d);
        if(!e){if(errno)failed|=complain(path);break;}
        if(!strcmp(e->d_name,".") || !strcmp(e->d_name,".."))continue;
        char child[PATH_MAX];int k=snprintf(child,sizeof child,"%s%s%s",path,
            path[strlen(path)-1]=='/'?"":"/",e->d_name);
        if(k<0 || (size_t)k>=sizeof child){failed=1;continue;}
        walk(child,depth+1,root);
    }
    if(closedir(d)<0)failed|=complain(path);
}
int main(int argc,char **argv)
{
    int first=1;
    while(first<argc && argv[first][0]!='-' && strcmp(argv[first],"!") && strcmp(argv[first],"("))first++;
    args=argv;argc_=argc;pos=first;now=time(NULL);
    /* Depth options apply to the whole traversal. */
    for(int i=first;i<argc;){
        if(!strcmp(argv[i],"-maxdepth") || !strcmp(argv[i],"-mindepth")){
            unsigned long n;
            if(i+1>=argc || number(argv[i+1],10,&n)<0 || n>256)return usage("find [path ...] [expression]");
            if(!strcmp(argv[i],"-maxdepth"))maxdepth=n;else mindepth=n;
            memmove(argv+i,argv+i+2,(size_t)(argc-i-1)*sizeof *argv);argc-=2;argc_=argc;
        }else if(!strcmp(argv[i],"-exec")){
            while(i<argc && strcmp(argv[i],";"))i++;
            if(i<argc)i++;
        }else i++;
    }
    int root=pos<argc?expression():add(TRUE,0,0);
    if(bad || pos!=argc){free(nodes);return usage("find [path ...] [expression]");}
    if(first==1)walk(".",0,root);else for(int i=1;i<first;i++)walk(argv[i],0,root);
    free(nodes);return failed || finish_output()?1:0;
}
