#include "common.h"
#include <dirent.h>
#include <sys/wait.h>
#include <time.h>
/* POSIX ustar, regular files, directories and symbolic links. */
struct header {
    char name[100],mode[8],uid[8],gid[8],size[12],mtime[12],sum[8],type,link[100];
    char magic[6],version[2],uname[32],gname[32],major[8],minor[8],prefix[155],pad[12];
};
_Static_assert(sizeof(struct header)==512,"ustar block");
static int allread(int fd,void *buf,size_t n)
{
    char *p=buf;
    while(n){ssize_t k=read(fd,p,n);if(k<0 && errno==EINTR)continue;
        if(k<=0){errno=EIO;return -1;
        }p+=k;n-=(size_t)k;}
    return 0;
}
static int octal(const char *s,size_t n,unsigned long long *v)
{
    unsigned long long x=0;size_t i=0;
    while(i<n && s[i]==' ')i++;
    for(;i<n && s[i] && s[i]!=' ';i++){
        if(s[i]<'0' || s[i]>'7' || x>(~0ULL-(unsigned)(s[i]-'0'))/8)return -1;
        x=x*8+(unsigned)(s[i]-'0');
    }
    for(;i<n;i++)if(s[i] && s[i]!=' ')return -1;
    *v=x;return 0;
}
static unsigned checksum(const struct header *h)
{
    const unsigned char *p=(const unsigned char *)h;unsigned sum=0;
    for(unsigned i=0;i<512;i++)sum+=i>=148 && i<156?' ':p[i];
    return sum;
}
static int field(char *dest,size_t cap,const char *s,size_t n)
{
    size_t i=0;while(i<n && s[i])i++;
    if(i>=cap)return -1;
        memcpy(dest,s,i);dest[i]=0;return 0;
}
/* Reject absolute paths and parent components. Never traverse symlinks
 * when creating an archive member on disk. */
static int safe_name(const char *s)
{
    if(!*s || *s=='/')return 0;
    while(*s){
        while(*s=='/')s++;
        const char *p=s;while(*s && *s!='/')s++;
        if(s-p==2 && p[0]=='.' && p[1]=='.')return 0;
    }
    return 1;
}
static int parents(const char *path)
{
    char p[PATH_MAX];size_t n=strlen(path);if(n>=sizeof p){errno=ENAMETOOLONG;return -1;
        }
    memcpy(p,path,n+1);
    for(size_t i=1;i<n;i++)if(p[i]=='/'){
        p[i]=0;struct stat st;
        if(lstat(p,&st)<0){
            if(errno!=ENOENT || mkdir(p,0777)<0)return -1;
        }else if(!S_ISDIR(st.st_mode)){errno=ENOTDIR;return -1;
        }
        p[i]='/';
    }
    return 0;
}
static int skip_data(int fd,unsigned long long n,int out)
{
    unsigned char buf[8192];unsigned long long remaining=n;
    while(remaining){
        size_t k=remaining>sizeof buf?sizeof buf:(size_t)remaining;
        if(allread(fd,buf,k)<0 || (out>=0 && send_bytes(out,buf,k)<0))return -1;
        remaining-=k;
    }
    size_t pad=(size_t)((512-n%512)%512);
    return pad?allread(fd,buf,pad):0;
}
static int read_archive(int fd,int list,int verbose)
{
    int failed=0;
    for(;;){
        struct header h;if(allread(fd,&h,sizeof h)<0)return complain("tar archive");
        const unsigned char *bytes=(const unsigned char *)&h;unsigned sum=0;
        for(unsigned i=0;i<512;i++)sum+=bytes[i];
        if(!sum)break;
        unsigned long long stored,size,mode;
        if(octal(h.sum,sizeof h.sum,&stored)<0 || stored!=checksum(&h) ||
           octal(h.size,sizeof h.size,&size)<0 || octal(h.mode,sizeof h.mode,&mode)<0){
            dprintf(2,"tar: invalid header or checksum\n");return 1;
        }
        char name[PATH_MAX],prefix[156],link[101];
        if(field(name,sizeof name,h.name,sizeof h.name)<0 ||
           field(prefix,sizeof prefix,h.prefix,sizeof h.prefix)<0 ||
           field(link,sizeof link,h.link,sizeof h.link)<0)return 1;
        if(*prefix){
            size_t a=strlen(prefix),b=strlen(name);
            if(a+b+2>sizeof name)return 1;
            memmove(name+a+1,name,b+1);memcpy(name,prefix,a);name[a]='/';
        }
        if(!safe_name(name)){dprintf(2,"tar: unsafe member: %s\n",name);return 1;
        }
        if(list || verbose)puts(name);
        if(list){if(skip_data(fd,size,-1)<0)return complain("tar archive");
        continue;
        }
        int out=-1,ok=1;
        if(parents(name)<0){failed|=complain(name);ok=0;}
        if(ok && (h.type=='5')){
            size_t n=strlen(name);while(n>1 && name[n-1]=='/')name[--n]=0;
            if(mkdir(name,(unsigned)mode&0777)<0){
                struct stat st;if(errno!=EEXIST || lstat(name,&st)<0 || !S_ISDIR(st.st_mode))failed|=complain(name);
            }
        }else if(ok && (h.type=='2')){
            if(!safe_name(link)){dprintf(2,"tar: unsafe link: %s\n",link);failed=1;}
            else if(symlink(link,name)<0)failed|=complain(name);
        }else if(ok && (h.type==0 || h.type=='0')){
            struct stat st;
            if(!lstat(name,&st) && !S_ISREG(st.st_mode)){
                dprintf(2,"tar: refusing non-regular target: %s\n",name);failed=1;
            }else {
                out=open(name,O_WRONLY|O_CREAT|O_TRUNC|O_NOFOLLOW,(unsigned)mode&0777);
                if(out<0)failed|=complain(name);
            }
        }else if(ok){
            dprintf(2,"tar: unsupported member type %c: %s\n",h.type,name);failed=1;
        }
        if(skip_data(fd,size,out)<0){if(out>=0)close(out);return complain("tar archive");
        }
        if(out>=0 && close(out)<0)failed|=complain(name);
    }
    return failed;
}
static int put_oct(char *s,size_t n,unsigned long long x)
{
    char temp[32];size_t i=0;do{temp[i++]=(char)('0'+(x&7));x>>=3;}while(x);
    if(i+1>n)return -1;
        memset(s,'0',n);s[n-1]=0;
    for(size_t j=0;j<i;j++)s[n-2-j]=temp[j];
    return 0;
}
static struct stat archive_stat;
static int have_archive_stat;
static int write_member(int fd,const char *name,int verbose,unsigned depth)
{
    if(depth>256 || !safe_name(name)){errno=EINVAL;return complain(name);
        }
    struct stat st;if(lstat(name,&st)<0)return complain(name);
    /* Exclude the output archive when it is inside a source directory. */
    if(have_archive_stat && st.st_dev==archive_stat.st_dev && st.st_ino==archive_stat.st_ino)
        return 0;
    struct header h={0};size_t len=strlen(name);
    if(len>sizeof h.name){
        const char *split=strrchr(name,'/');
        while(split && ((size_t)(split-name)>sizeof h.prefix || strlen(split+1)>sizeof h.name)){
            const char *p=split;while(p>name && p[-1]!='/')p--;if(p==name){split=NULL;break;
        }split=p-1;
        }
        if(!split){errno=ENAMETOOLONG;return complain(name);
        }
        memcpy(h.prefix,name,(size_t)(split-name));strcpy(h.name,"");memcpy(h.name,split+1,strlen(split+1));
    }else memcpy(h.name,name,len);
    unsigned long long size=0;
    if(S_ISDIR(st.st_mode))h.type='5';
    else if(S_ISREG(st.st_mode)){h.type='0';size=(unsigned long long)st.st_size;}
    else if(S_ISLNK(st.st_mode)){
        h.type='2';ssize_t n=readlink(name,h.link,sizeof h.link);
        if(n<0 || (size_t)n>=sizeof h.link){errno=ENAMETOOLONG;return complain(name);
        }
    }else {dprintf(2,"tar: unsupported type: %s\n",name);return 1;
        }
    memcpy(h.magic,"ustar",5);memcpy(h.version,"00",2);
    if(put_oct(h.mode,sizeof h.mode,st.st_mode&07777)<0 ||
       put_oct(h.uid,sizeof h.uid,st.st_uid)<0 || put_oct(h.gid,sizeof h.gid,st.st_gid)<0 ||
       put_oct(h.size,sizeof h.size,size)<0 || put_oct(h.mtime,sizeof h.mtime,st.st_mtime<0?0:(unsigned long long)st.st_mtime)<0){
        errno=EOVERFLOW;return complain(name);
    }
    memset(h.sum,' ',sizeof h.sum);
    if(put_oct(h.sum,7,checksum(&h))<0)return 1;
        h.sum[7]=' ';
    if(verbose)dprintf(2,"%s\n",name);
    if(send_bytes(fd,&h,sizeof h)<0)return complain("tar output");
    if(h.type=='0'){
        int in=open(name,O_RDONLY|O_NOFOLLOW);if(in<0)return complain(name);
        unsigned char buf[8192]={0};unsigned long long left=size;
        while(left){
            size_t n=left>sizeof buf?sizeof buf:(size_t)left;
            if(allread(in,buf,n)<0 || send_bytes(fd,buf,n)<0){close(in);return complain(name);
        }
            left-=n;
        }
        close(in);size_t pad=(size_t)((512-size%512)%512);
        memset(buf,0,pad);if(pad && send_bytes(fd,buf,pad)<0)return complain("tar output");
    }else if(h.type=='5'){
        DIR *d=opendir(name);if(!d)return complain(name);
        int failed=0;
        for(;;){
            errno=0;struct dirent *e=readdir(d);
            if(!e){if(errno)failed|=complain(name);break;
        }
            if(!strcmp(e->d_name,".") || !strcmp(e->d_name,".."))continue;
            char child[PATH_MAX];int n=snprintf(child,sizeof child,"%s/%s",name,e->d_name);
            if(n<0 || (size_t)n>=sizeof child){failed=1;continue;
        }
            failed|=write_member(fd,child,verbose,depth+1);
        }
        closedir(d);return failed;
    }
    return 0;
}
int main(int argc,char **argv)
{
    int create=0,extract=0,list=0,zip=0,verbose=0,c;const char *archive="-";
    while((c=getopt(argc,argv,"cxtzvf:"))!=-1)switch(c){
    case 'c':create=1;break;
        case 'x':extract=1;break;
        case 't':list=1;break;
    case 'z':zip=1;break;
        case 'v':verbose=1;break;
        case 'f':archive=optarg;break;
    default:return usage("tar -c|-x|-t [-zv] [-f archive] [file ...]");
    }
    if(create+extract+list!=1 || (create && optind==argc) || (!create && optind!=argc))
        return usage("tar -c|-x|-t [-zv] [-f archive] [file ...]");
    int fd=!strcmp(archive,"-")?(create?1:0):open(archive,create?O_WRONLY|O_CREAT:O_RDONLY,0666);
    if(fd<0)return complain(archive);
    if(create && fd>2){
        if(fstat(fd,&archive_stat)<0){close(fd);return complain(archive);}
        have_archive_stat=1;
        for(int i=optind;i<argc;i++){
            struct stat st;
            if(!lstat(argv[i],&st) && st.st_dev==archive_stat.st_dev && st.st_ino==archive_stat.st_ino){
                dprintf(2,"tar: archive is also an input: %s\n",argv[i]);close(fd);return 1;
            }
        }
        if(S_ISREG(archive_stat.st_mode) && ftruncate(fd,0)<0){close(fd);return complain(archive);}
    }
    int child=-1,stream=fd;
    if(zip){
        int p[2];if(pipe(p)<0)return complain("pipe");
        child=fork();if(child<0)return complain("fork");
        if(!child){
            if(create){dup2(p[0],0);dup2(fd,1);}else{dup2(fd,0);dup2(p[1],1);}
            close(p[0]);close(p[1]);if(fd>2)close(fd);
            if(create)execlp("gzip","gzip","-c",(char *)0);
            else execlp("gzip","gzip","-dc",(char *)0);
            _exit(127);
        }
        close(create?p[0]:p[1]);stream=create?p[1]:p[0];
    }
    int failed=0;
    if(create){
        for(int i=optind;i<argc;i++)failed|=write_member(stream,argv[i],verbose,0);
        unsigned char end[1024]={0};if(send_bytes(stream,end,sizeof end)<0)failed|=complain("tar output");
    }else {
        failed|=read_archive(stream,list,verbose);
        /* Consume the entire gzip stream so the inflater verifies its trailer
         * and the child can report CRC/truncation errors. */
        if(zip && !failed){
            unsigned char discard[4096];ssize_t n;
            do{n=read(stream,discard,sizeof discard);}while(n>0 || (n<0 && errno==EINTR));
            if(n<0)failed|=complain("tar stream");
        }
    }
    if(stream!=fd && close(stream)<0)failed|=complain("tar stream");
    if(fd>2 && close(fd)<0)failed|=complain(archive);
    if(child>0){int status;if(waitpid(child,&status,0)<0 || !WIFEXITED(status) || WEXITSTATUS(status))failed=1;}
    return failed|finish_output();
}
