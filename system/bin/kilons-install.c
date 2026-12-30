#include <sys/ioctl.h>
#include <fcntl.h>
#include <unistd.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <time.h>
#include <stdlib.h>
#include <termios.h>
#include <signal.h>
#include "../install/image.h"
#include "../../include/partition_uuid.h"

static struct ki_workspace work __attribute__((aligned(4096)));
static unsigned char bounce[4096] __attribute__((aligned(4096)));
struct context { int source,target; };
static uint32_t crc_table[256];
static int styled(void);
static void meter(const char *phase,unsigned percent,unsigned *last) {
    if(percent>100)percent=100;
    unsigned interval=styled()?5:25;
    if(percent<100 && percent/interval==*last/interval)return;
    *last=percent;
    if(styled()) {
        printf("\r\033[2K  %s [",phase);
        for(unsigned i=0;i<20;i++)putchar(i<percent/5?'#':'-');
        printf("] %3u%%",percent);
        if(percent==100)putchar('\n');
    } else printf("  %s: %u%%\n",phase,percent);
    fflush(stdout);
}
static int verify_payload(int fd,uint64_t sectors,uint64_t *image_sectors) {
    if(sectors<2 || pread(fd,bounce,512,0)!=512 || memcmp(bounce,"KILINST1",8))return -1;
    uint64_t bytes=ki_u64(bounce+8);
    uint32_t expected=ki_u32(bounce+16);
    if(bytes%512 || bytes/512!=sectors-1)return -1;
    for(unsigned i=0;i<256;i++) {
        uint32_t v=i;
        for(unsigned j=0;j<8;j++)v=(v>>1)^(0xedb88320U&(0U-(v&1U)));
        crc_table[i]=v;
    }
    uint32_t crc=~0U;
    unsigned last=0;
    for(uint64_t off=0;off<bytes;) {
        size_t n=bytes-off>sizeof bounce?sizeof bounce:(size_t)(bytes-off);
        if(pread(fd,bounce,n,(off_t)(off+512))!=(ssize_t)n)return -1;
        for(size_t i=0;i<n;i++)crc=crc_table[(crc^bounce[i])&255]^(crc>>8);
        off+=n;
        meter("Verifying image",(unsigned)(off*100/bytes),&last);
    }
    if((~crc)!=expected)return -1;
    *image_sectors=bytes/512;return 0;
}
static int read_at(void *ctx,int dest,uint64_t offset,void *buffer,size_t n) {
    struct context *c=ctx;int fd=dest?c->target:c->source;
    if(offset>0x7fffffffffffffffULL || n>0x7fffffffffffffffULL-offset)return -1;
    size_t done=0;
    while(done<n) {
        size_t part=n-done;if(part>sizeof bounce)part=sizeof bounce;
        ssize_t got=pread(fd,bounce,part,(off_t)(offset+done+(dest?0:512)));
        if(got!=(ssize_t)part)return -1;
        memcpy((unsigned char *)buffer+done,bounce,part);done+=part;
    }
    return 0;
}
static int write_at(void *ctx,uint64_t offset,const void *buffer,size_t n) {
    struct context *c=ctx;
    if(n>sizeof bounce || offset>0x7fffffffffffffffULL || n%512 || offset%512)return -1;
    memcpy(bounce,buffer,n);
    ssize_t got=pwrite(c->target,bounce,n,(off_t)offset);
    return got==(ssize_t)n?0:-1;
}
static int sync_disk(void *ctx) {return fsync(((struct context *)ctx)->target);}
static int styled(void) {
    const char *term=getenv("TERM");
    return isatty(1) && !getenv("NO_COLOR") && (!term || strcmp(term,"dumb"));
}
static void progress(void *ctx,unsigned p) {
    (void)ctx;
    static unsigned last;
    meter("Copying and verifying",p,&last);
}
static void heading(const char *title) {
    if(styled())printf("\n\033[1;36m%s\033[0m\n",title);
    else printf("\n%s\n",title);
}
/* Identifiers are not authentication secrets. When hardware entropy is
 * unavailable, use a time-based private UUID version 8 for disk identity. */
static uint64_t mix64(uint64_t x) {
    x=(x^(x>>30))*0xbf58476d1ce4e5b9ULL;
    x=(x^(x>>27))*0x94d049bb133111ebULL;
    return x^(x>>31);
}
static int make_id(unsigned char out[16],uint64_t sectors) {
    if(getentropy(out,16)==0) {
        out[7]=(out[7]&15U)|0x40U;out[8]=(out[8]&63U)|0x80U;
        return 0;
    }
    struct timespec real,mono;
    if(clock_gettime(CLOCK_REALTIME,&real)<0 || clock_gettime(CLOCK_MONOTONIC,&mono)<0)
        return -1;
    uint32_t lo,hi;
    __asm__ volatile("rdtsc" : "=a"(lo),"=d"(hi));
    uint64_t seed=mix64((uint64_t)real.tv_sec ^ ((uint64_t)real.tv_nsec<<32) ^
        ((uint64_t)hi<<32) ^ lo ^ sectors ^ ((uint64_t)getpid()<<16));
    uint64_t a=mix64(seed ^ (uint64_t)mono.tv_sec);
    uint64_t b=mix64(seed ^ ((uint64_t)mono.tv_nsec<<32) ^ 0x9e3779b97f4a7c15ULL);
    ki_p64(out,a);ki_p64(out+8,b);
    out[7]=(out[7]&15U)|0x80U;out[8]=(out[8]&63U)|0x80U;
    return 0;
}
static int identity(int fd,struct block_identity *id) {
    return ioctl(fd,KILONS_BLKGETIDENTITY,id);
}
/* Inspect the same boundaries used by the kernel's blank-disk claim.
 * This is not a scan of the whole disk. */
static int blank_edges(int fd,uint64_t sectors) {
    if(sectors<2048 || sectors>0x7fffffffffffffffULL/512)return -1;
    for(unsigned side=0;side<2;side++)for(unsigned i=0;i<1024;i+=8) {
        uint64_t lba=(side?sectors-1024:0)+i;
        if(pread(fd,bounce,sizeof bounce,(off_t)(lba*512))!=(ssize_t)sizeof bounce)return -1;
        for(size_t j=0;j<sizeof bounce;j++)if(bounce[j])return 0;
    }
    return 1;
}
static const char *table_name(unsigned table) {
    return table==BLOCK_TABLE_GPT?"GPT":table==BLOCK_TABLE_MBR?"MBR":"none";
}
/* Only an explicit y or Y authorizes writing. EOF, empty input, and any
 * other answer cancel. Discard the rest of an overlong line. */
static int confirm_install(void) {
    char answer[32];
    printf("Continue? [y/N] ");fflush(stdout);
    if(!fgets(answer,sizeof answer,stdin))return 0;
    size_t end=strcspn(answer,"\r\n");
    if(!answer[end]) {
        int ch;while((ch=getchar())!='\n' && ch!=EOF){}
        return 0;
    }
    answer[end]=0;
    return (answer[0]=='y' || answer[0]=='Y') && !answer[1];
}
static void warn_existing(const char *path,const struct block_identity *id,int boundary) {
    if(id->table==BLOCK_TABLE_GPT || id->table==BLOCK_TABLE_MBR)
        printf("Warning: %s already contains a partition table (%s).\n",path,table_name(id->table));
    else
        printf("Warning: %s contains existing data or disk metadata.\n",path);
    if(boundary==0)puts("  Nonzero data was found at the disk boundaries.");
    if(id->flags&(BLOCK_ID_DEGRADED|BLOCK_ID_CONFLICT))
        puts("  The partition table may be damaged or conflicting.");
    puts("Warning: Target is not blank. Existing data will be overwritten.");
    puts("  Installation replaces the partition table and overwrites disk data.");
    puts("  This does not securely erase every sector.");
}
/* Keep the numbered lines stable for serial consoles and automation. */
static unsigned list(char paths[64][32],int details) {
    unsigned count=0;
    for(unsigned i=0;i<64;i++) {
        char path[32];snprintf(path,sizeof path,"/dev/disk%u",i);
        int fd=open(path,O_RDONLY);if(fd<0)continue;
        struct block_identity id;
        if(!identity(fd,&id) && id.parent==UINT32_MAX && (id.flags&BLOCK_ID_INSTALLABLE)) {
            printf("%u. %s  %llu MiB  table=%u\n",count+1,path,
                   (unsigned long long)(id.sectors/2048),id.table);
            if(details)printf("   %s | %s%s%s\n",table_name(id.table),
                id.flags&BLOCK_ID_WRITABLE?"writable":"read-only",
                id.flags&BLOCK_ID_FLUSH?" | flush supported":" | flush unavailable",
                id.flags&(BLOCK_ID_DEGRADED|BLOCK_ID_CONFLICT)?" | check partition table":"");
            strcpy(paths[count++],path);
        }
        close(fd);
    }
    return count;
}
static int parse_number(const char *s,unsigned limit) {
    unsigned n=0;
    if(!*s)return -1;
    for(;*s;s++) {
        if(*s<'0' || *s>'9' || n>limit/10+1)return -1;
        n=n*10+(unsigned)(*s-'0');
        if(n>limit)return -1;
    }
    return n?(int)n:-1;
}
static volatile sig_atomic_t menu_interrupted;
static void menu_signal(int sig) {(void)sig;menu_interrupted=1;}
/* Read one key at a time on a terminal. The same numbered menu also works
 * over a line-oriented console or with redirected input. */
static int menu_line(char *line,size_t size,unsigned count) {
    struct termios old,edit;
    if(!isatty(0) || tcgetattr(0,&old)<0) {
        if(!fgets(line,(int)size,stdin))return 0;
        line[strcspn(line,"\r\n")]=0;
        return 1;
    }
    edit=old;edit.c_lflag&=~(tcflag_t)(ICANON|ECHO|ECHONL);
    edit.c_cc[VMIN]=1;edit.c_cc[VTIME]=0;
    struct sigaction action={.sa_handler=menu_signal},prev_int,prev_term;
    sigemptyset(&action.sa_mask);
    if(sigaction(SIGINT,&action,&prev_int)<0)return 0;
    if(sigaction(SIGTERM,&action,&prev_term)<0){sigaction(SIGINT,&prev_int,NULL);return 0;}
    if(tcsetattr(0,TCSANOW,&edit)<0) {
        sigaction(SIGINT,&prev_int,NULL);sigaction(SIGTERM,&prev_term,NULL);return 0;
    }
    size_t used=0;unsigned choice=0;int state=0,ok=0;
    menu_interrupted=0;line[0]=0;
    printf("Disk number (empty to cancel): ");fflush(stdout);
    while(!menu_interrupted) {
        unsigned char ch;ssize_t n=read(0,&ch,1);
        if(n<0 && errno==EINTR)continue;
        if(n!=1)break;
        if(state) {
            if(state==1){state=ch=='['?2:0;continue;}
            state=0;
            if((ch=='A' || ch=='B') && count) {
                if(!choice)choice=1;
                else if(ch=='A' && choice>1)choice--;
                else if(ch=='B' && choice<count)choice++;
                used=0;line[0]=0;
                printf("\r\033[2KDisk number (empty to cancel): %u",choice);fflush(stdout);
            }
            continue;
        }
        if(ch==27){state=1;continue;}
        if(ch=='\r' || ch=='\n') {
            if(!used && choice)snprintf(line,size,"%u",choice);
            putchar('\n');fflush(stdout);ok=1;break;
        }
        if(ch==4 && !used)break;
        if(ch==8 || ch==127) {
            if(used){line[--used]=0;printf("\b \b");fflush(stdout);}
            else if(choice){choice=0;printf("\r\033[2KDisk number (empty to cancel): ");fflush(stdout);}
            continue;
        }
        if((ch>='0' && ch<='9') || (!used && (ch=='?' || ch=='r' || ch=='q'))) {
            if(choice){choice=0;printf("\r\033[2KDisk number (empty to cancel): ");}
            if(used+1<size){line[used++]=(char)ch;line[used]=0;putchar(ch);fflush(stdout);}
        }
    }
    tcsetattr(0,TCSANOW,&old);
    sigaction(SIGINT,&prev_int,NULL);sigaction(SIGTERM,&prev_term,NULL);
    if(!ok)putchar('\n');
    return ok;
}
static void usage(void) {
    puts("Usage: kilons-install [--list | --dry-run [DISK] | DISK [UUID] |");
    puts("                      --resume DISK | --abort DISK]");
    puts("Run without arguments for the guided installer. --dry-run never writes.");
    puts("Use a hyphenated UUID or 32 legacy raw GPT hexadecimal digits.");
}
static const char *reason(int rc) {
    switch(rc) {
    case KI_SMALL:return "disk is too small";
    case KI_READ:return "could not read the installation image";
    case KI_INVALID:return "invalid partition table or boot configuration";
    case KI_WRITE:return "disk write failed";
    case KI_SYNC:return "disk flush failed";
    case KI_VERIFY:return "read-back verification failed";
    default:return "unknown error";
    }
}
int main(int argc,char **argv) {
    static char paths[64][32];
    char selected[32];
    int recover=0,abort_install=0,dry_run=0;
    if(argc==2 && (!strcmp(argv[1],"--help") || !strcmp(argv[1],"-h"))) {usage();return 0;}
    if(argc==2 && !strcmp(argv[1],"--list")) {
        puts("Installable physical disks");return list(paths,1)?0:1;
    }
    if(argc>=2 && !strcmp(argv[1],"--dry-run")) {
        if(argc>3){usage();return 2;}
        dry_run=1;argv[1]=argc==3?argv[2]:NULL;argc=argv[1]?2:1;
    } else if(argc>=2 && (!strcmp(argv[1],"--resume") || !strcmp(argv[1],"--abort"))) {
        if(argc!=3){usage();return 2;}
        recover=1;abort_install=!strcmp(argv[1],"--abort");
        argv[1]=argv[2];argc=2;
    }
    if(argc==1) {
        heading("kilons installation");
        puts("  Select a whole disk. Existing data requires explicit confirmation.");
        puts("  Use Up/Down and Enter, or enter a number. ? help, r rescan, q cancel.");
        for(;;) {
            unsigned count=list(paths,1);
            if(!count){puts("No installable physical disks found. Check the disk controller and boot media.");return 1;}
            char line[32];
            if(!isatty(0)) {printf("Disk number (empty to cancel): ");fflush(stdout);}
            if(!menu_line(line,sizeof line,count))return 1;
            if(!*line || !strcmp(line,"q")){puts("Installation cancelled.");return 1;}
            if(!strcmp(line,"r")){puts("Rescanning disks...");continue;}
            if(!strcmp(line,"?")) {
                puts("Choose the whole disk to install onto. Existing data requires confirmation.");
                puts("Use --dry-run DISK to verify the image and disk size without writing.");
                continue;
            }
            int n=parse_number(line,count);
            if(n<0){puts("Invalid selection. Enter a listed number.");continue;}
            strcpy(selected,paths[n-1]);argv[1]=selected;argc=2;break;
        }
    }
    if(argc<2 || argc>3 || !strncmp(argv[1],"--",2)) {usage();return 2;}
    int source=-1,target=-1;
    struct block_identity si={0},ti={0};
    for(unsigned i=0;i<64;i++) {
        char path[32];snprintf(path,sizeof path,"/dev/disk%u",i);
        int fd=open(path,O_RDONLY);if(fd<0)continue;
        struct block_identity id;
        if(!identity(fd,&id) && (id.flags&BLOCK_ID_INSTALL_SOURCE)) {
            if(source>=0){close(fd);puts("Ambiguous installation payload");close(source);return 1;}
            si=id;source=fd;continue;
        }
        close(fd);
    }
    if(source<0){puts("Boot the installation media first");return 1;}
    uint64_t image_sectors=0;
    puts("[1/3] Verifying installation payload...");
    if(verify_payload(source,si.sectors,&image_sectors)<0) {
        puts("Installation payload is damaged.");close(source);return 1;
    }
    target=open(argv[1],dry_run?O_RDONLY:O_RDWR);
    if(target<0) {
        printf("Cannot open %s (errno %d). Check the disk path and access rights.\n",argv[1],errno);
        close(source);return 1;
    }
    if(identity(target,&ti)<0 || ti.parent!=UINT32_MAX ||
       !(ti.flags&BLOCK_ID_INSTALLABLE) || (ti.flags&BLOCK_ID_INSTALL_SOURCE) ||
       ti.sectors<image_sectors) {
        puts("Target must be an installable whole disk large enough for the payload");
        if(target>=0)close(target);
        close(source);return 1;
    }
    printf("[2/3] Target %s | %llu MiB | %s\n",argv[1],
           (unsigned long long)(ti.sectors/2048),table_name(ti.table));
    struct context ctx={source,target};
    struct ki_io io={&ctx,read_at,write_at,sync_disk,progress};
    int rc=ki_validate(&io,&work,image_sectors,ti.sectors);
    if(rc){printf("Image validation failed: %s (%d)\n",reason(rc),rc);close(target);close(source);return 1;}
    int existing=0,blank=0;
    if(!recover) {
        blank=blank_edges(target,ti.sectors);
        if(blank<0) {
            puts("Cannot check the target disk. No disk data was written.");
            close(target);close(source);return 1;
        }
        existing=!blank || ti.table!=BLOCK_TABLE_NONE ||
                 (ti.flags&(BLOCK_ID_DEGRADED|BLOCK_ID_CONFLICT));
        if(!existing)puts("  Target boundary check passed.");
    }
    if(dry_run) {
        puts("Preflight complete. No disk data was written.");
        if(existing)warn_existing(argv[1],&ti,blank);
        puts("The installer will recheck the disk before writing.");
        close(target);close(source);return 0;
    }
    if(abort_install) {
        char answer[128],expected[128];
        printf("Abort installation on %s? This clears partition metadata.\n",argv[1]);
        printf("Type ABORT %s: ",argv[1]);fflush(stdout);
        if(!fgets(answer,sizeof answer,stdin))goto cancelled;
        answer[strcspn(answer,"\r\n")]=0;
        snprintf(expected,sizeof expected,"ABORT %s",argv[1]);
        if(strcmp(answer,expected))goto cancelled;
        if(ioctl(target,KILONS_BLKINSTALLRECOVER)<0) {
            puts("No matching incomplete installation marker.");close(target);close(source);return 1;
        }
        rc=ki_abort(&io,&work,ti.sectors);
        close(target);close(source);
        puts(rc?"Abort failed.":"Installation metadata cleared. Remaining data was not erased.");
        return rc?1:0;
    }
    unsigned char uuid[16];int have_uuid=0;
    if(argc==3) {
        size_t length=strlen(argv[2]);
        /* Preserve the original 32-digit raw GPT argument. Hyphenated
         * UUIDs use the standard text representation shown by lsblk. */
        if(length==32)have_uuid=ku_parse_raw(argv[2],32,uuid);
        else if(length==36)have_uuid=ku_parse(argv[2],36,uuid);
    } else if(make_id(uuid,ti.sectors)==0)have_uuid=1;
    if(!have_uuid || !ku_nonzero(uuid)) {
        puts("A nonzero, unique UUID is required. Supply standard hexadecimal UUID text.");
        close(target);close(source);return 1;
    }
    if(recover) {
        char answer[128],expected[128];
        printf("Type INSTALL %s to write this disk: ",argv[1]);fflush(stdout);
        if(strlen(argv[1])>110 || !fgets(answer,sizeof answer,stdin))goto cancelled;
        snprintf(expected,sizeof expected,"INSTALL %s",argv[1]);
        answer[strcspn(answer,"\r\n")]=0;
        if(strcmp(answer,expected))goto cancelled;
    } else {
        if(existing)warn_existing(argv[1],&ti,blank);
        else {
            puts("Target appears blank at the checked boundaries.");
            puts("Installation will overwrite the target partition table and installation area.");
        }
        if(!confirm_install())goto cancelled;
    }
    if(ioctl(target,recover?KILONS_BLKINSTALLRECOVER:
                    existing?KILONS_BLKINSTALLOVERWRITE:KILONS_BLKINSTALLCLAIM)<0) {
        printf("Target refused or unavailable (errno %d). No installation was started.\n",errno);
        close(target);close(source);return 1;
    }
    puts("[3/3] Writing and verifying. Do not interrupt.");
    rc=ki_install(&io,&work,image_sectors,ti.sectors,uuid);
    close(target);close(source);
    if(rc) {
        printf("Installation incomplete: %s (%d). Check the target before using --resume or --abort.\n",reason(rc),rc);
        return 1;
    }
    puts("Installation complete. Remove the installation media and boot from the disk.");
    return 0;
cancelled:
    puts("Installation cancelled.");close(target);close(source);return 1;
}
