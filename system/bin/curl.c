#include "httpclient.h"
int main(int argc,char **argv)
{
    int c,head=0,headers=0,follow=0,fail=0,quiet=0,errors=0;
    const char *output=NULL;
    while((c=getopt(argc,argv,"IifLsSo:"))!=-1)switch(c){
    case 'I':head=headers=1;break;
        case 'i':headers=1;break;
    case 'L':follow=1;break;
        case 'f':fail=1;break;
    case 's':quiet=1;break;
        case 'S':errors=1;break;
    case 'o':output=optarg;break;
        default:return usage("curl [-IifLsS] [-o file] URL ...");
    }
    if(optind==argc)return usage("curl [-IifLsS] [-o file] URL ...");
    int failed=0;
    for(int i=optind;i<argc;i++){
        int fd=1;
        if(output && strcmp(output,"-")){
            fd=open(output,O_WRONLY|O_CREAT|O_TRUNC,0666);
            if(fd<0){if(!quiet || errors)complain(output);failed=1;continue;
        }
        }
        if(http_get(argv[i],fd,head,headers,fail,follow,quiet)<0){
            if(!quiet || errors)complain("curl");
            failed=1;
        }
        if(fd!=1 && close(fd)<0){if(!quiet || errors)complain(output);failed=1;}
    }
    return failed;
}
