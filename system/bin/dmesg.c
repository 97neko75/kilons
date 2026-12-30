#include "common.h"
#include "../libc/syscall_internal.h"
#include "../../include/boot_log.h"

int main(int argc,char **argv) {
    if(argc==2 && (!strcmp(argv[1],"-h") || !strcmp(argv[1],"--help"))) {
        puts("Usage: dmesg\nPrint the kernel message log.");
        return finish_output();
    }
    if(argc!=1)return usage("dmesg");
    char buf[256];
    long offset=0;
    for(;;) {
        long n=k_posix_result(k_syscall3(KILONS_SYS_BOOT_LOG,offset,(long)buf,sizeof buf));
        if(n<0)return complain("dmesg");
        if(!n)return 0;
        if(send_bytes(1,buf,(size_t)n)<0)return complain("stdout");
        offset+=n;
    }
}
