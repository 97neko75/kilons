#include "common.h"
#include <pwd.h>
#include <sys/wait.h>
/* Local policy, owned by root. No password prompt is implemented.
 * The only accepted rules are "USER ALL=(root) NOPASSWD: ALL" or
 * the same prefix followed by one absolute command path. */
static int trusted(const char *path,int directory)
{
    struct stat s;
    if(lstat(path,&s)<0 || s.st_uid!=0 || (s.st_mode&0022))return 0;
    return directory?S_ISDIR(s.st_mode):S_ISREG(s.st_mode);
}
static int authorized(uid_t uid,const char *command)
{
    if(!trusted("/etc",1) || !trusted("/etc/sudoers",0))return 0;
    struct passwd *pw=getpwuid(uid);if(!pw)return 0;
    char user[128];size_t len=strlen(pw->pw_name);
    if(len>=sizeof user)return 0;
        memcpy(user,pw->pw_name,len+1);
    FILE *f=fopen("/etc/sudoers","r");if(!f)return 0;
    char line[1024];int allowed=0;
    while(fgets(line,sizeof line,f)){
        size_t n=strlen(line);
        if(n && line[n-1]=='\n')line[--n]=0;
        else if(!feof(f)){int ch;while((ch=fgetc(f))!=EOF && ch!='\n'){}continue;
        }
        if(n && line[n-1]=='\r')line[--n]=0;
        char *p=line;while(*p==' ' || *p=='\t')p++;
        size_t u=strlen(user);if(strncmp(p,user,u))continue;
        p+=u;
        while(*p==' ' || *p=='\t')p++;
        const char rule[]="ALL=(root) NOPASSWD:";
        if(strncmp(p,rule,sizeof rule-1))continue;
        p+=sizeof rule-1;
        while(*p==' ' || *p=='\t')p++;
        if(!strcmp(p,"ALL") || (command && !strcmp(p,command))){allowed=1;break;
        }
    }
    fclose(f);return allowed;
}
/* Check every component of the executable path. */
static int trusted_command(const char *path)
{
    char buf[PATH_MAX];if(!realpath(path,buf) || buf[0]!='/')return 0;
    for(char *p=buf+1;*p;p++)if(*p=='/'){
        *p=0;int ok=trusted(buf,1);*p='/';if(!ok)return 0;
    }
    return trusted(buf,0) && access(buf,X_OK)==0;
}
int main(int argc,char **argv)
{
    int list=0,c;while((c=getopt(argc,argv,"ln"))!=-1)
        if(c=='l')list=1;else if(c!='n')return usage("sudo [-ln] command [args ...]");
    uid_t caller=getuid();
    if(list){
        if(caller==0 || authorized(caller,NULL)){puts("sudo: local NOPASSWD policy permits commands as root");return 0;
        }
        dprintf(2,"sudo: no matching policy\n");return 1;
    }
    if(optind==argc)return usage("sudo [-n] command [args ...]");
    char path[PATH_MAX];const char *name=argv[optind];
    if(strchr(name,'/')){
        if(name[0]!='/' || !realpath(name,path)){dprintf(2,"sudo: use an existing absolute command path\n");return 1;
        }
    }else{
        const char *dirs[]={"/bin/","/usr/bin/","/sbin/"};
        int found=0;
        for(unsigned i=0;i<sizeof dirs/sizeof *dirs;i++){
            int n=snprintf(path,sizeof path,"%s%s",dirs[i],name);
            if(n>0 && (size_t)n<sizeof path && access(path,X_OK)==0){found=1;break;
        }
        }
        if(!found){dprintf(2,"sudo: command not found: %s\n",name);return 1;
        }
    }
    if(geteuid()!=0 || (caller!=0 && (!authorized(caller,path) || !trusted_command(path)))){
        dprintf(2,"sudo: permission denied by local policy\n");return 1;
    }
    if(setresgid(0,0,0)<0 || setresuid(0,0,0)<0)return complain("sudo");
    char *env[]={"PATH=/bin:/usr/bin:/sbin","HOME=/root","USER=root","LOGNAME=root","SHELL=/bin/sh",NULL};
    execve(path,argv+optind,env);return complain(path);
}
