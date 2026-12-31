#include "common.h"
#include <dirent.h>
#include <time.h>
#include <pwd.h>
#include <grp.h>
struct entry {char *name;struct stat st;int valid;};
static int all,detail,dir_only,reverse,failed,human,mark,recursive,sort_time,sort_size;
static int compare(const void *a,const void *b)
{
    const struct entry *x=a,*y=b;
    int cmp=0;
    if(x->valid && y->valid){
        if(sort_time && x->st.st_mtime!=y->st.st_mtime)cmp=x->st.st_mtime>y->st.st_mtime?-1:1;
        else if(sort_size && x->st.st_size!=y->st.st_size)cmp=x->st.st_size>y->st.st_size?-1:1;
    }
    if(!cmp)cmp=strcmp(x->name,y->name);
    return reverse?-cmp:cmp;
}
static void describe(const char *path,const char *name,const struct stat *st)
{
    if(detail && st) {
        char mode[11]="----------";
        if(S_ISDIR(st->st_mode))mode[0]='d';
        else if(S_ISLNK(st->st_mode))mode[0]='l';
        else if(S_ISFIFO(st->st_mode))mode[0]='p';
        else if(S_ISCHR(st->st_mode))mode[0]='c';
        else if(S_ISBLK(st->st_mode))mode[0]='b';
        else if(S_ISSOCK(st->st_mode))mode[0]='s';
        for(int i=0;i<9;i++)if(st->st_mode&(0400u>>i))mode[i+1]="rwx"[i%3];
        if(st->st_mode&S_ISUID)mode[3]=mode[3]=='x'?'s':'S';
        if(st->st_mode&S_ISGID)mode[6]=mode[6]=='x'?'s':'S';
        if(st->st_mode&S_ISVTX)mode[9]=mode[9]=='x'?'t':'T';
        char owner[64],group[64];
        struct passwd *pw=getpwuid(st->st_uid);
        if(pw && pw->pw_name)snprintf(owner,sizeof owner,"%s",pw->pw_name);
        else snprintf(owner,sizeof owner,"%u",(unsigned)st->st_uid);
        struct group *gr=getgrgid(st->st_gid);
        if(gr && gr->gr_name)snprintf(group,sizeof group,"%s",gr->gr_name);
        else snprintf(group,sizeof group,"%u",(unsigned)st->st_gid);
        printf("%s %lu %-8s %-8s ",mode,(unsigned long)st->st_nlink,owner,group);
        if(human){
            unsigned long long n=st->st_size<0?0:(unsigned long long)st->st_size,rem=0;unsigned unit=0;
            while(n>=1024 && unit<6){rem=n%1024;n/=1024;unit++;}
            unsigned long long tenth=(rem*10+512)/1024;
            if(unit && n<10 && tenth<10)printf("%llu.%llu%c ",n,tenth," KMGTPE"[unit]);
            else if(unit)printf("%llu%c ",n+(tenth>=5)," KMGTPE"[unit]);
            else printf("%llu ",n);
        }else printf("%ld ",(long)st->st_size);
        time_t when=st->st_mtime;
        struct tm tm;char date[48];
        if(localtime_r(&when,&tm) && strftime(date,sizeof date,"%b %d %H:%M",&tm))
            printf("%s ",date);
        else printf("??? ?? ??:?? ");
    }
    fputs(name,stdout);
    if(detail && st && S_ISLNK(st->st_mode)) {
        char target[PATH_MAX];ssize_t n=readlink(path,target,sizeof target);
        if(n>=0 && (size_t)n<sizeof target)printf(" -> %.*s",(int)n,target);
    }
    if(mark && st){
        char c=S_ISDIR(st->st_mode)?'/':S_ISLNK(st->st_mode)?'@':S_ISFIFO(st->st_mode)?'|':
            S_ISSOCK(st->st_mode)?'=':(st->st_mode&0111)?'*':0;
        if(c)putchar(c);
    }
    putchar('\n');
}
static void list_dir(const char *path,unsigned depth)
{
    DIR *dir=opendir(path);if(!dir){failed=complain(path);return;}
    struct entry *entries=NULL;size_t n=0,cap=0;
    for(;;) {
        errno=0;struct dirent *d=readdir(dir);
        if(!d){if(errno)failed=complain(path);break;}
        if(!all && d->d_name[0]=='.')continue;
        if(n==cap) {
            if(cap>SIZE_MAX/(2*sizeof *entries)){errno=ENOMEM;failed=complain("ls");break;}
            size_t next=cap?cap*2:32;struct entry *p=realloc(entries,next*sizeof *p);
            if(!p){failed=complain("ls");break;}entries=p;cap=next;
        }
        size_t len=strlen(d->d_name);char *name=malloc(len+1);
        if(!name){failed=complain("ls");break;}
        memcpy(name,d->d_name,len+1);
        struct entry e={.name=name,.valid=0};
        if(detail || mark || recursive || sort_time || sort_size) {
            char full[PATH_MAX];int k=snprintf(full,sizeof full,"%s/%s",path,name);
            if(k<0 || (size_t)k>=sizeof full){errno=ENAMETOOLONG;failed=complain(path);}
            else if(lstat(full,&e.st)<0)failed=complain(full);
            else e.valid=1;
        }
        entries[n++]=e;
    }
    if(closedir(dir)<0)failed=complain(path);
    if(n)qsort(entries,n,sizeof *entries,compare);
    for(size_t i=0;i<n;i++) {
        char full[PATH_MAX];int k=snprintf(full,sizeof full,"%s/%s",path,entries[i].name);
        describe(k>=0 && (size_t)k<sizeof full?full:"",entries[i].name,
                 entries[i].valid?&entries[i].st:NULL);
    }
    if(recursive && depth<256){
        for(size_t i=0;i<n;i++){
            if(!entries[i].valid || !S_ISDIR(entries[i].st.st_mode) ||
               !strcmp(entries[i].name,".") || !strcmp(entries[i].name,".."))continue;
            char full[PATH_MAX];int k=snprintf(full,sizeof full,"%s/%s",path,entries[i].name);
            if(k<0 || (size_t)k>=sizeof full){failed=1;continue;}
            printf("\n%s:\n",full);list_dir(full,depth+1);
        }
    }
    for(size_t i=0;i<n;i++)free(entries[i].name);
    free(entries);
}
int main(int argc,char **argv)
{
    int c;
    while((c=getopt(argc,argv,"aldr1hFRtS"))!=-1) {
        if(c=='a')all=1;else if(c=='l')detail=1;else if(c=='d')dir_only=1;
        else if(c=='r')reverse=1;else if(c=='h')human=1,detail=1;else if(c=='F')mark=1;
        else if(c=='R')recursive=1;else if(c=='t')sort_time=1,sort_size=0;
        else if(c=='S')sort_size=1,sort_time=0;else if(c=='1'){}else return usage("ls [-aldr1hFRtS] [path ...]");
    }
    int count=argc-optind,i=optind,printed=0;
    do {
        const char *path=count?argv[i]:".";
        struct stat st;
        if(lstat(path,&st)<0){failed=complain(path);continue;}
        if(S_ISDIR(st.st_mode) && !dir_only) {
            if(count>1)printf("%s%s:\n",printed++?"\n":"",path);
            list_dir(path,0);
        } else {if(count>1 && printed++){} describe(path,path,&st);}
    }while(++i<argc);
    return failed|finish_output();
}
