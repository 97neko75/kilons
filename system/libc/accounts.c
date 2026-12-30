/* Read the standard text databases. No password hashes are kept here. */
#include <pwd.h>
#include <unistd.h>
#include <grp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <stdint.h>

static _Thread_local char pwbuf[2048],grbuf[2048];
static _Thread_local struct passwd pw;
static _Thread_local struct group gr;
static _Thread_local FILE *pwstream,*grstream;
static char *field(char **p) {
    if(!*p)return NULL;
    char *s=*p,*e=strchr(s,':');
    if(e){*e=0;*p=e+1;}else *p=NULL;
    return s;
}
static int number(const char *s,unsigned *out) {
    if(!s || !*s)return 0;
    unsigned n=0;
    while(*s) {
        unsigned d=(unsigned char)*s++-'0';
        if(d>9 || n>(UINT32_MAX-d)/10)return 0;
        n=n*10+d;
    }
    *out=n;return 1;
}
static int line(FILE *f,char *buf,size_t size) {
    if(size<2)return ERANGE;
    if(!fgets(buf,(int)(size>0x7fffffff?0x7fffffff:size),f))return ferror(f)?EIO:0;
    size_t n=strlen(buf);
    if(n && buf[n-1]=='\n')buf[--n]=0;
    else if(!feof(f)) {
        int c;while((c=fgetc(f))!=EOF && c!='\n'){}
        return ERANGE;
    }
    return 1;
}
static int parse_pw(char *buf,struct passwd *out) {
    char *p=buf,*a[7];unsigned uid,gid;
    for(int i=0;i<7;i++)if(!(a[i]=field(&p)))return 0;
    if(p || !*a[0] || !number(a[2],&uid) || !number(a[3],&gid))return 0;
    *out=(struct passwd){a[0],a[1],uid,gid,a[4],a[5],a[6]};return 1;
}
static int parse_gr(char *buf,size_t size,struct group *out) {
    char *p=buf,*a[4];unsigned gid;
    for(int i=0;i<4;i++)if(!(a[i]=field(&p)))return 0;
    if(p || !*a[0] || !number(a[2],&gid))return 0;
    size_t count=*a[3]?1:0;
    for(char *s=a[3];*s;s++)if(*s==',')count++;
    uintptr_t end=(uintptr_t)buf+size;
    if(count+1>size/sizeof(char *))return 0;
    uintptr_t ptr=(end-(count+1)*sizeof(char *))&~(uintptr_t)(sizeof(char *)-1);
    if(ptr<(uintptr_t)a[3]+strlen(a[3])+1)return 0;
    /* The caller reserves space after the original line before calling. */
    char **members=(char **)ptr;
    char *s=a[3];
    for(size_t i=0;i<count;i++) {
        members[i]=s;char *comma=strchr(s,',');
        if(comma){*comma=0;s=comma+1;}
    }
    members[count]=NULL;
    *out=(struct group){a[0],a[1],gid,members};return 1;
}
/* read the line into the first half, reserving aligned pointer storage */
static int lookup_pw(const char *name,uid_t id,int by_name,struct passwd *out,
                     char *buf,size_t size,struct passwd **result) {
    if(!out || !buf || !result || (by_name && !name))return EINVAL;
    *result=NULL;
    FILE *f=fopen("/etc/passwd","r");if(!f)return errno;
    int rc;
    while((rc=line(f,buf,size))==1) {
        if(parse_pw(buf,out) && (by_name?!strcmp(name,out->pw_name):id==out->pw_uid)) {
            *result=out;break;
        }
    }
    fclose(f);return rc==1?0:rc;
}
static int lookup_gr(const char *name,gid_t id,int by_name,struct group *out,
                     char *buf,size_t size,struct group **result) {
    if(!out || !buf || !result || (by_name && !name))return EINVAL;
    *result=NULL;
    FILE *f=fopen("/etc/group","r");if(!f)return errno;
    int rc;
    /* Reserve one pointer per possible comma plus alignment. */
    size_t line_size=size/(sizeof(char *)+2);
    if(line_size<2){fclose(f);return ERANGE;}
    while((rc=line(f,buf,line_size))==1) {
        if(parse_gr(buf,size,out) && (by_name?!strcmp(name,out->gr_name):id==out->gr_gid)) {
            *result=out;break;
        }
    }
    fclose(f);return rc==1?0:rc;
}
int getpwnam_r(const char *n,struct passwd *p,char *b,size_t z,struct passwd **r) {return lookup_pw(n,0,1,p,b,z,r);}
int getpwuid_r(uid_t id,struct passwd *p,char *b,size_t z,struct passwd **r) {return lookup_pw(NULL,id,0,p,b,z,r);}
int getgrnam_r(const char *n,struct group *p,char *b,size_t z,struct group **r) {return lookup_gr(n,0,1,p,b,z,r);}
int getgrgid_r(gid_t id,struct group *p,char *b,size_t z,struct group **r) {return lookup_gr(NULL,id,0,p,b,z,r);}
struct passwd *getpwnam(const char *n) {struct passwd *r=NULL;int e=getpwnam_r(n,&pw,pwbuf,sizeof pwbuf,&r);if(e)errno=e;return r;}
struct passwd *getpwuid(uid_t id) {struct passwd *r=NULL;int e=getpwuid_r(id,&pw,pwbuf,sizeof pwbuf,&r);if(e)errno=e;return r;}
struct group *getgrnam(const char *n) {struct group *r=NULL;int e=getgrnam_r(n,&gr,grbuf,sizeof grbuf,&r);if(e)errno=e;return r;}
struct group *getgrgid(gid_t id) {struct group *r=NULL;int e=getgrgid_r(id,&gr,grbuf,sizeof grbuf,&r);if(e)errno=e;return r;}
void endpwent(void) {if(pwstream)fclose(pwstream);pwstream=NULL;}
void setpwent(void) {endpwent();pwstream=fopen("/etc/passwd","r");}
struct passwd *getpwent(void) {
    if(!pwstream)pwstream=fopen("/etc/passwd","r");
    if(!pwstream)return NULL;
    int rc;while((rc=line(pwstream,pwbuf,sizeof pwbuf))==1)if(parse_pw(pwbuf,&pw))return &pw;
    if(rc)errno=rc;
    return NULL;
}
void endgrent(void) {if(grstream)fclose(grstream);grstream=NULL;}
void setgrent(void) {endgrent();grstream=fopen("/etc/group","r");}
struct group *getgrent(void) {
    if(!grstream)grstream=fopen("/etc/group","r");
    if(!grstream)return NULL;
    int rc;while((rc=line(grstream,grbuf,sizeof grbuf/(sizeof(char *)+2)))==1)
        if(parse_gr(grbuf,sizeof grbuf,&gr))return &gr;
    if(rc)errno=rc;
    return NULL;
}

/* The initial kilons login session uses its real UID as its login identity. */
int getlogin_r(char *buf,size_t size)
{
    if(!buf || !size)return ERANGE;
    struct passwd pwbuf,*found=NULL;char storage[1024];
    int rc=getpwuid_r(getuid(),&pwbuf,storage,sizeof storage,&found);
    if(rc)return rc;
    if(!found)return ENXIO;
    size_t n=strlen(found->pw_name)+1;
    if(n>size)return ERANGE;
    memcpy(buf,found->pw_name,n);return 0;
}
char *getlogin(void)
{
    static _Thread_local char name[256];
    int rc=getlogin_r(name,sizeof name);
    if(rc){errno=rc;return NULL;}
    return name;
}
