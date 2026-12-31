#include "common.h"
static void format(const char *fmt,const char *path,const struct stat *s)
{
    for(;*fmt;fmt++) {
        if(*fmt!='%' || !fmt[1]){putchar((unsigned char)*fmt);continue;}
        switch(*++fmt) {
        case '%':putchar('%');break;
        case 'n':fputs(path,stdout);break;
        case 's':printf("%ld",(long)s->st_size);break;
        case 'i':printf("%lu",(unsigned long)s->st_ino);break;
        case 'h':printf("%lu",(unsigned long)s->st_nlink);break;
        case 'a':printf("%lo",(unsigned long)s->st_mode&07777);break;
        case 'u':printf("%u",(unsigned)s->st_uid);break;
        case 'g':printf("%u",(unsigned)s->st_gid);break;
        case 'd':printf("%lu",(unsigned long)s->st_dev);break;
        case 'Y':printf("%ld",(long)s->st_mtime);break;
        case 'F':fputs(S_ISDIR(s->st_mode)?"directory":S_ISLNK(s->st_mode)?"symbolic link":
                        S_ISREG(s->st_mode)?"regular file":S_ISFIFO(s->st_mode)?"fifo":"special file",stdout);break;
        case 'm':case 't':putchar(*fmt);break;
        default:putchar('%');putchar((unsigned char)*fmt);break;
        }
    }
}
int main(int argc,char **argv)
{
    int follow=0,c,failed=0;const char *fmt=NULL;
    while((c=getopt(argc,argv,"Lc:"))!=-1) {
        if(c=='L')follow=1;else if(c=='c')fmt=optarg;
        else return usage("stat [-L] [-c format] path ...");
    }
    if(optind==argc)return usage("stat [-L] [-c format] path ...");
    for(int i=optind;i<argc;i++) {
        struct stat s;
        if((follow?stat(argv[i],&s):lstat(argv[i],&s))<0){failed=complain(argv[i]);continue;}
        if(fmt)format(fmt,argv[i],&s);
        else printf("  File: %s\n  Size: %ld  Inode: %lu  Links: %lu\n  Mode: %lo  Uid: %u  Gid: %u",
                    argv[i],(long)s.st_size,(unsigned long)s.st_ino,(unsigned long)s.st_nlink,
                    (unsigned long)s.st_mode&07777,(unsigned)s.st_uid,(unsigned)s.st_gid);
        putchar('\n');
    }
    return failed|finish_output();
}
