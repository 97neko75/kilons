/* Exercise the same PTY descriptor paths used by the kernel. */
#include <kilons/posix.h>
#include <kilons/process.h>
#include <kilons/vfs.h>
#include <kilons/memory.h>
#include "../include/terminal.h"
#include "../include/pty_abi.h"
#include "../include/fcntl_flags.h"
#include <stdint.h>
#include <stdbool.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
bool vm_user_check(uint64_t p,uint64_t n,bool w){(void)w;return p && n<=8192 && p<=UINT64_MAX-n;}
void *kmalloc(size_t n){return malloc(n);}
bool kfree(void *p){free(p);return true;}
void ring3_shared_file_read(unsigned dev,uint64_t ino,uint64_t off,void *data,uint64_t len) {
    (void)dev;(void)ino;(void)off;(void)data;(void)len;
}
void ring3_shared_file_truncate(unsigned dev,uint64_t ino,uint64_t size) {
    (void)dev;(void)ino;(void)size;
}
void ring3_shared_file_write(unsigned dev,uint64_t ino,uint64_t off,const void *data,uint64_t len) {
    (void)dev;(void)ino;(void)off;(void)data;(void)len;
}
void console_putc(char c){(void)c;}
void console_write(const char *s){(void)s;}
void console_clear(void){}
int keyboard_available(void){return 0;}
char keyboard_poll(void){return 0;}
uint64_t interrupt_ticks(void){return 0;}
int ring3_wait_status(uint32_t p,int c,int *s){(void)p;(void)c;(void)s;return -10;}
int ring3_terminal_signal(uint32_t p,int s){(void)p;(void)s;return 0;}
bool ring3_signal_ignored_or_blocked(uint32_t p,int s){(void)p;(void)s;return false;}
uint32_t memory_free_pages(void){return 2048;}
static long call(long nr,uint64_t a,uint64_t b,uint64_t c){return posix_dispatch(nr,a,b,c);}
#define P(x) ((uint64_t)(uintptr_t)(x))
int main(void) {
    vfs_init();
    assert(process_create_child(1,0) && process_start(1));
    assert(posix_task_begin(1));
    /* eventfd uses the same descriptor lifetime and poll paths as Qt. */
    assert(call(KILONS_SYS_EVENTFD,0,0x80000000U,0)==-22);
    int ev=(int)call(KILONS_SYS_EVENTFD,0,O_NONBLOCK|O_CLOEXEC,0);assert(ev>=0);
    uint64_t value=0;
    assert(call(0,ev,P(&value),8)==-11);
    assert(call(0,ev,P(&value),7)==-22);
    struct pollfd poll_event={ev,POLLIN|POLLOUT,0};
    assert(posix_poll(1,&poll_event,1,false)==1 && poll_event.revents==POLLOUT);
    value=UINT64_MAX;
    assert(call(1,ev,P(&value),8)==-22);
    value=UINT64_MAX-1;
    assert(call(1,ev,P(&value),8)==8);
    value=1;
    assert(call(1,ev,P(&value),8)==-11);
    assert(posix_poll(1,&poll_event,1,false)==1 && poll_event.revents==POLLIN);
    int evcopy=(int)call(32,ev,0,0);assert(evcopy>=0);
    assert(call(3,ev,0,0)==0);
    assert(call(0,evcopy,P(&value),8)==8 && value==UINT64_MAX-1);
    assert(call(3,evcopy,0,0)==0);
    ev=(int)call(KILONS_SYS_EVENTFD,3,1|O_NONBLOCK,0);assert(ev>=0);
    for(unsigned i=0;i<3;i++)assert(call(0,ev,P(&value),8)==8 && value==1);
    assert(call(0,ev,P(&value),8)==-11);
    assert(call(3,ev,0,0)==0);
    puts("eventfd counter, semaphore, poll and descriptor lifetime PASS");
    char path[32],buf[64];int id=-1,locked=-1;
    int m=(int)call(2,P("/dev/ptmx"),2|O_NONBLOCK,0);assert(m>=0);
    assert(call(KILONS_SYS_TTY,m,KILONS_TIOCGPTN,P(&id))==0 && id>=0 && id<64);
    assert(call(KILONS_SYS_TTY,m,KILONS_TIOCGPTLCK,P(&locked))==0 && locked==1);
    snprintf(path,sizeof path,"/dev/pts/%d",id);
    assert(call(2,P(path),2|O_NONBLOCK,0)==-13);
    locked=0;
    assert(call(KILONS_SYS_TTY,m,KILONS_TIOCSPTLCK,P(&locked))==0);
    int s=(int)call(2,P(path),2|O_NONBLOCK|O_NOCTTY,0);assert(s>=0);
    assert(call(1,m,P("abc\n"),4)==4);
    int available=-1;
    assert(call(KILONS_SYS_TTY,s,KILONS_FIONREAD,P(&available))==0 && available==4);
    assert(call(KILONS_SYS_TTY,s,KILONS_FIONREAD,0)==-14);
    assert(call(0,s,P(buf),sizeof buf)==4 && !memcmp(buf,"abc\n",4));
    assert(call(0,m,P(buf),sizeof buf)==4 && !memcmp(buf,"abc\n",4));
    assert(call(1,s,P("out"),3)==3);
    assert(call(0,m,P(buf),sizeof buf)==3 && !memcmp(buf,"out",3));
    assert(call(0,m,P(buf),sizeof buf)==-11);
    assert(call(KILONS_SYS_TTY,m,KILONS_FIONREAD,P(&available))==0 && available==0);
    assert(call(KILONS_SYS_TTY,m,KILONS_TIOCNOTTY,0)==-25);
    struct kilons_winsize size={40,120,0,0},out={0};
    assert(call(KILONS_SYS_TTY,m,KILONS_TIOCSWINSZ,P(&size))==0);
    assert(call(KILONS_SYS_TTY,s,KILONS_TIOCGWINSZ,P(&out))==0 && out.rows==40 && out.cols==120);
    struct termios attr;
    assert(call(KILONS_SYS_TTY,s,KILONS_TCGET,P(&attr))==0);
    attr.c_lflag=0;
    assert(call(KILONS_SYS_TTY,s,KILONS_TCSET,P(&attr))==0);
    assert(call(1,m,P("x"),1)==1 && call(0,s,P(buf),1)==1 && buf[0]=='x');
    int copy=(int)call(32,m,0,0);assert(copy>=0);
    assert(call(3,m,0,0)==0);
    assert(call(1,s,P("y"),1)==1 && call(0,copy,P(buf),1)==1 && buf[0]=='y');
    assert(call(3,copy,0,0)==0 && call(0,s,P(buf),1)==0);
    assert(call(3,s,0,0)==0);
    posix_task_end();puts("PTY allocation, lock, canonical/raw I/O, winsize and lifetime PASS");
}
