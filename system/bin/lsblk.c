#include "common.h"
#include <dirent.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <errno.h>
#include <bits/block_identity.h>
#include "../../include/partition_uuid.h"

static int is_disk(const char *s) {
    if(strncmp(s,"disk",4) || !s[4])return 0;
    for(s+=4;*s;s++)if(*s<'0' || *s>'9')return 0;
    return 1;
}
int main(int argc,char **argv) {
    if(argc!=1)return usage("lsblk");
    (void)argv;
    DIR *dir=opendir("/dev");
    if(!dir)return complain("/dev");
    puts("NAME           BYTES        ACCESS TABLE PART UUID                                 LABEL");
    int failed=0;
    struct dirent *entry;
    while((entry=readdir(dir))) {
        if(!is_disk(entry->d_name))continue;
        char path[160];
        if(strlcpy(path,"/dev/",sizeof path)>=sizeof path ||
           strlcat(path,entry->d_name,sizeof path)>=sizeof path){failed=1;continue;}
        int fd=open(path,O_RDONLY);
        if(fd<0) {
            /* Raw disk access is privileged. Stat still exposes the size
             * and type, so show the device without claiming its table or
             * write capability is known. */
            if(errno==EACCES || errno==EPERM) {
                struct stat st;
                if(stat(path,&st)==0 && S_ISBLK(st.st_mode) && st.st_size>=0) {
                    printf("%-14s %lu ? - 0 - (details require root)\n",
                           path,(unsigned long)st.st_size);
                    continue;
                }
            }
            failed|=complain(path);continue;
        }
        struct block_identity id;
        if(ioctl(fd,KILONS_BLKGETIDENTITY,&id)<0){failed|=complain(path);close(fd);continue;}
        close(fd);
        char uuid[37]="-";
        if(id.table==BLOCK_TABLE_GPT && id.number)ku_format(id.partition_uuid,uuid,1);
        const char *table=id.table==BLOCK_TABLE_GPT?"GPT":id.table==BLOCK_TABLE_MBR?"MBR":"-";
        printf("%-14s %lu %s %s %u %s %s%s\n",path,(unsigned long)(id.sectors*512),
               id.flags&BLOCK_ID_WRITABLE?"rw":"ro",table,id.number,uuid,id.name,
               id.flags&BLOCK_ID_DEGRADED?" [degraded]":"");
    }
    if(closedir(dir)<0)failed=1;
    return failed|finish_output();
}
