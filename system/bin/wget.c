#include "httpclient.h"
static int name_for(const char *url,char out[PATH_MAX])
{
    struct url u;if(parse_url(url,&u)<0)return -1;
    const char *end=strchr(u.path,'?');if(!end)end=u.path+strlen(u.path);
    const char *start=end;while(start>u.path && start[-1]!='/')start--;
    size_t n=(size_t)(end-start);
    if(!n){strcpy(out,"index.html");return 0;}
    if(n>=PATH_MAX || (n==1 && *start=='.') || (n==2 && !memcmp(start,"..",2)))return (errno=EINVAL),-1;
    memcpy(out,start,n);out[n]=0;return 0;
}
int main(int argc,char **argv)
{
    int c,quiet=0;const char *output=NULL;
    while((c=getopt(argc,argv,"qO:"))!=-1)
        if(c=='q')quiet=1;else if(c=='O')output=optarg;else return usage("wget [-q] [-O file|-] URL");
    if(argc-optind!=1)return usage("wget [-q] [-O file|-] URL");
    const char *url=argv[optind];char name[PATH_MAX];
    if(!output){if(name_for(url,name)<0){if(!quiet)complain("wget");return 1;}output=name;}
    int fd=1,created=0;
    char candidate[PATH_MAX];
    if(strcmp(output,"-")){
        if(output==name){
            /* Keep earlier downloads. Select name.1, name.2, ... atomically. */
            for(unsigned i=0;i<10000;i++){
                int n=i?snprintf(candidate,sizeof candidate,"%s.%u",output,i):
                        snprintf(candidate,sizeof candidate,"%s",output);
                if(n<0 || (size_t)n>=sizeof candidate){errno=ENAMETOOLONG;break;}
                fd=open(candidate,O_WRONLY|O_CREAT|O_EXCL,0666);
                if(fd>=0){output=candidate;created=1;break;}
                if(errno!=EEXIST)break;
            }
        }else{
            /* -O names the output explicitly and replaces its contents. */
            fd=open(output,O_WRONLY|O_CREAT|O_TRUNC,0666);
        }
        if(fd<0){if(!quiet)complain(output);return 1;}
    }
    int failed=http_get(url,fd,0,0,1,1,quiet)<0;
    int e=errno;
    if(fd!=1 && close(fd)<0){failed=1;e=errno;}
    if(failed && created)unlink(output);
    if(failed && !quiet){errno=e;complain("wget");}
    return failed;
}
