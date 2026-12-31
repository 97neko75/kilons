#include "fileops.h"
/* Parse clauses left to right, so permission copies see earlier changes. */
static int mode_value(const char *s,unsigned original,unsigned mask,unsigned *result)
{
    unsigned long n;
    if(!number(s,8,&n) && n<=07777){*result=(unsigned)n;return 0;}
    unsigned mode=original&07777;
    if(!*s)return -1;
    while(*s){
        unsigned who=0,perm=0,special=0;int explicit=0;
        while(*s && strchr("ugoa",*s)){
            explicit=1;
            if(*s=='u' || *s=='a')who|=0700;
            if(*s=='g' || *s=='a')who|=0070;
            if(*s=='o' || *s=='a')who|=0007;
            s++;
        }
        if(!explicit)who=0777;
        unsigned allowed=explicit?who:(who&~mask);
        if(!*s || !strchr("+-=",*s))return -1;
        do {
            char op=*s++;perm=0;special=0;
            while(*s && !strchr("+-=,",*s)){
                unsigned bit=0;
                switch(*s++){
                case 'r':bit=0444;break;
                case 'w':bit=0222;break;
                case 'x':bit=0111;break;
                case 'X':if(S_ISDIR(original) || (mode&0111))bit=0111;break;
                case 's':special|=((who&0700)?04000:0)|((who&0070)?02000:0);break;
                case 't':if(who&0007)special|=01000;break;
                case 'u':bit=((mode>>6)&7)*0111;break;
                case 'g':bit=((mode>>3)&7)*0111;break;
                case 'o':bit=(mode&7)*0111;break;
                default:return -1;
                }
                perm|=bit;
            }
            perm&=allowed;
            if(op=='=')mode&=~(allowed|((who&0700)?04000:0)|((who&0070)?02000:0)|((who&0007)?01000:0));
            if(op=='-')mode&=~(perm|special);else mode|=perm|special;
        }while(*s && strchr("+-=",*s));
        if(*s==','){s++;if(!*s)return -1;}
        else if(*s)return -1;
    }
    *result=mode;return 0;
}
static int change(const char *path,const char *mode,unsigned mask,int recursive,unsigned depth)
{
    if(depth>256){errno=ELOOP;return complain(path);}
    struct stat st;if(lstat(path,&st)<0)return complain(path);
    if(S_ISLNK(st.st_mode)){
        if(depth)return 0;
        if(stat(path,&st)<0)return complain(path);
    }
    unsigned value;if(mode_value(mode,(unsigned)st.st_mode,mask,&value)<0){
        dprintf(2,"chmod: invalid mode: %s\n",mode);return 1;
    }
    int failed=0;
    /* Grant/revoke directory access after descending. */
    if(recursive && S_ISDIR(st.st_mode)){
        char **names;size_t n;
        if(directory_names(path,&names,&n)<0)failed|=complain(path);
        else {
            for(size_t i=0;i<n;i++){
                char p[PATH_MAX];if(child_path(p,path,names[i])<0)failed|=complain(path);
                else failed|=change(p,mode,mask,1,depth+1);
            }
            free_names(names,n);
        }
    }
    if(chmod(path,value)<0)failed|=complain(path);
    return failed;
}
int main(int argc,char **argv)
{
    int recursive=0,c;while((c=getopt(argc,argv,"R"))!=-1)
        if(c=='R')recursive=1;else return usage("chmod [-R] mode file ...");
    if(argc-optind<2)return usage("chmod [-R] mode file ...");
    const char *mode=argv[optind++];unsigned mask=umask(0);umask(mask);
    unsigned check;if(mode_value(mode,0,mask,&check)<0)return usage("chmod [-R] mode file ...");
    int failed=0;for(;optind<argc;optind++)failed|=change(argv[optind],mode,mask,recursive,0);
    return failed;
}
