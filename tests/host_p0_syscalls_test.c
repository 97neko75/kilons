/* Host-only syscall boundary/FD-lifetime regression. VFS and POSIX backend
 * are real; user-memory permissions are modeled with explicit test regions.
 * Actual hardware page-table behavior requires the QEMU guest tests. */
#include <kilons/posix.h>
#include "../include/dirent.h"
#include "../include/local_socket.h"
#include "../include/internet_socket.h"
#include "../include/terminal.h"
#include "../include/resource_abi.h"
#include "../include/fcntl_flags.h"
#include <kilons/vfs.h>
#include <kilons/ramfs.h>
#include <kilons/process.h>
#include <kilons/memory.h>
#include <kilons/net.h>
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <assert.h>

#define MAX_REGIONS 32
struct region {uintptr_t a,b;bool writable;};
static struct region regions[MAX_REGIONS];
static unsigned nregions;
static void reset_regions(void){nregions=0;}
static void region(const void *p,size_t n,bool writable) {
    assert(nregions<MAX_REGIONS && n>0);
    uintptr_t start=(uintptr_t)p;
    assert(start+n>=start);
    regions[nregions++]=(struct region){start,start+n,writable};
}
bool vm_user_check(uint64_t address,uint64_t len,bool writable) {
    if(!address || len>UINTPTR_MAX || address>UINTPTR_MAX-len)return false;
    for(unsigned i=0;i<nregions;i++) {
        if(address>=regions[i].a && address+len<=regions[i].b &&
           (!writable || regions[i].writable))return true;
    }
    return false;
}
static uint64_t ticks;
uint64_t interrupt_ticks(void){return ticks;}
void console_putc(char c){(void)c;}
void console_write(const char *s){(void)s;}
void console_clear(void){}
static const char *keys="";
int keyboard_available(void){return !!*keys;}
char keyboard_poll(void){return *keys?*keys++:0;}
int ring3_wait_status(uint32_t parent,int child,int *status){(void)parent;(void)child;(void)status;return -10;}
uint32_t memory_free_pages(void){return 2048;}
static long call(long nr,uint64_t a,uint64_t b,uint64_t c){return posix_dispatch((uint64_t)nr,a,b,c);}
#define PTR(v) ((uint64_t)(uintptr_t)(v))

static void terminal_test(void) {
    struct termios saved={0},raw={0};
    char buf[16];
    reset_regions();
    region(&saved,sizeof saved,true);
    region(&raw,sizeof raw,true);
    region(buf,sizeof buf,true);
    int available=-1;
    region(&available,sizeof available,true);
    assert(call(KILONS_SYS_TTY,0,KILONS_FIONREAD,PTR(&available))==0 && available==0);
    assert(call(KILONS_SYS_TTY,0,KILONS_TCGET,PTR(&saved))==0);
    assert((saved.c_lflag&(ICANON|ECHO))==(ICANON|ECHO));
    keys="ab";
    assert(posix_io_should_wait(1,0,false,1));
    keys="\bcd\nnext\004\004";
    assert(!posix_io_should_wait(1,0,false,1));
    assert(call(0,0,PTR(buf),2)==2 && !memcmp(buf,"ac",2));
    assert(call(0,0,PTR(buf),9)==2 && !memcmp(buf,"d\n",2));
    assert(call(0,0,PTR(buf),9)==4 && !memcmp(buf,"next",4));
    assert(call(0,0,PTR(buf),9)==0);
    raw=saved;
    raw.c_lflag=0;raw.c_cc[VMIN]=0;
    assert(call(KILONS_SYS_TTY,0,KILONS_TCSET,PTR(&raw))==0);
    assert(call(0,0,PTR(buf),8)==0);
    keys="\004";assert(call(0,0,PTR(buf),8)==1 && buf[0]==4);
    raw.c_cc[VTIME]=1;
    assert(!call(KILONS_SYS_TTY,0,KILONS_TCSET,PTR(&raw)));
    struct pollfd poll={0,POLLIN,0};
    assert(!posix_poll(1,&poll,1,false));
    assert(call(0,0,PTR(buf),8)==-11);
    ticks+=9;
    assert(posix_io_should_wait(1,0,false,8));
    ticks+=2;
    assert(!posix_io_should_wait(1,0,false,8));
    assert(call(0,0,PTR(buf),8)==0);
    assert(call(0,0,PTR(buf),8)==-11);
    ticks+=9;
    posix_cancel_input(1);
    assert(call(0,0,PTR(buf),8)==-11);
    ticks+=3;
    assert(posix_io_should_wait(1,0,false,8));
    keys="p";
    assert(call(0,0,PTR(buf),8)==1 && buf[0]=='p');
    raw.c_cc[VMIN]=3;
    assert(!call(KILONS_SYS_TTY,0,KILONS_TCSET,PTR(&raw)));
    assert(call(0,0,PTR(buf),8)==-11);
    ticks+=100;
    assert(posix_io_should_wait(1,0,false,8));
    keys="a";
    assert(posix_io_should_wait(1,0,false,8));
    ticks+=8;
    keys="b";
    assert(posix_io_should_wait(1,0,false,8));
    ticks+=5;
    assert(posix_io_should_wait(1,0,false,8));
    ticks+=6;
    assert(!posix_io_should_wait(1,0,false,8));
    assert(call(0,0,PTR(buf),8)==2 && !memcmp(buf,"ab",2));
    raw.c_cc[VTIME]=0;
    assert(!call(KILONS_SYS_TTY,0,KILONS_TCSET,PTR(&raw)));
    keys="cd";
    assert(!posix_poll(1,&poll,1,false));
    assert(posix_io_should_wait(1,0,false,8));
    assert(call(0,0,PTR(buf),2)==2 && !memcmp(buf,"cd",2));
    keys="xyz";
    assert(posix_poll(1,&poll,1,false)==1);
    uint64_t vec[]={PTR(buf),1,0,3},total;
    region(vec,sizeof vec,true);
    assert(posix_vector_io(false,0,PTR(vec),2,0,false,0,&total)==-14);
    vec[2]=PTR(buf+3);
    assert(posix_vector_io(false,0,PTR(vec),2,0,false,0,&total)==3);
    assert(buf[0]=='x' && !memcmp(buf+3,"yz",2));
    assert(!call(KILONS_SYS_TTY,0,KILONS_TCSET,PTR(&saved)));
    keys="x\ny\n";
    assert(posix_vector_io(false,0,PTR(vec),2,0,false,0,&total)==2);
    assert(buf[0]=='x' && buf[3]=='\n' && !strcmp(keys,"y\n"));
    keys="discarded";
    assert(call(KILONS_SYS_TTY,0,KILONS_TCSET+TCSAFLUSH,PTR(&saved))==0);
    assert(!*keys && posix_io_should_wait(1,0,false,1));
    puts("terminal canonical input, edit, EOF, VMIN/VTIME, poll, readv and flush PASS");
}

static void fifo_test(void) {
    static const char path[]="/tmp/named";
    char data[8]="fifo";
    reset_regions();
    region(path,sizeof path,false);
    region(data,sizeof data,true);
    assert(!call(KILONS_SYS_MKFIFOAT,AT_FDCWD,PTR(path),0600));
    for(unsigned i=0;i<48;i++) {
        int read_fd=call(2,PTR(path),O_RDONLY,0);
        assert(read_fd>=3 && posix_fifo_pending(1,read_fd));
        posix_fifo_cancel(1,read_fd);
        assert(call(3,read_fd,0,0)==-9);
        assert(call(2,PTR(path),O_NONBLOCK|O_WRONLY,0)==-6);
        int w=call(2,PTR(path),O_WRONLY,0);
        assert(w>=3 && posix_fifo_pending(1,w));
        int r=call(2,PTR(path),O_RDONLY|O_NONBLOCK,0);
        assert(r>=3 && !posix_fifo_pending(1,w));
        assert(call(0,r,PTR(data),1)==-11);
        assert(call(1,w,PTR(data),4)==4);
        assert(posix_task_clone(1,2));
        assert(!call(3,w,0,0));
        assert(call(0,r,PTR(data),4)==4 && !memcmp(data,"fifo",4));
        assert(call(0,r,PTR(data),1)==-11);
        posix_task_discard(2);
        assert(!call(0,r,PTR(data),1));
        assert(!call(3,r,0,0));
    }
    assert(!call(87,PTR(path),0,0));
    puts("RAMFS FIFO blocked open, cancellation, clone and last close PASS");
}

static void vector_and_socket_test(void) {
    struct vector {uint64_t base,length;};
    char src[]="one-two",dst[16]={0};
    struct vector vec[]={{PTR(src),3},{0,0},{PTR(src+3),4}};
    int fd[2];
    uint64_t total;
    reset_regions();
    region(src,sizeof src,false);region(dst,sizeof dst,true);
    region(vec,sizeof vec,true);region(fd,sizeof fd,true);
    assert(call(22,PTR(fd),0,0)==0);
    struct pollfd poll[]={{fd[0],POLLIN,0},{fd[1],POLLOUT,0}};
    assert(posix_poll(1,poll,2,false)==1 && poll[1].revents==POLLOUT);
    assert(posix_vector_io(true,fd[1],PTR(vec),0,0,false,0,&total)==-22);
    assert(posix_vector_io(true,fd[1],PTR(vec),4,0,false,0,&total)==-14);
    vec[2].base=UINT64_MAX;
    assert(posix_vector_io(true,fd[1],PTR(vec),3,0,false,0,&total)==-14);
    assert(posix_io_should_wait(1,fd[0],false,1));
    vec[2].length=INT64_MAX;
    assert(posix_vector_io(true,fd[1],PTR(vec),3,0,false,0,&total)==-22);
    vec[2]=(struct vector){PTR(src+3),4};
    assert(posix_vector_io(true,fd[1],PTR(vec),3,0,false,0,&total)==7 && total==7);
    assert(!posix_io_should_wait(1,fd[0],false,1));
    assert(call(3,fd[1],0,0)==0);
    assert(posix_poll(1,poll,2,false)==2 && poll[0].revents==(POLLIN|POLLHUP));
    assert(poll[1].revents==POLLNVAL);
    vec[0]=(struct vector){PTR(dst),2};vec[2]=(struct vector){PTR(dst+2),5};
    assert(posix_vector_io(false,fd[0],PTR(vec),3,0,false,0,&total)==7);
    assert(!memcmp(src,dst,7) && call(3,fd[0],0,0)==0);
    assert(posix_socket_call(KILONS_SYS_SOCKETPAIR,AF_UNIX,SOCK_STREAM,0,PTR(src),0)==-14);
    for(unsigned i=0;i<40;i++) {
        assert(!posix_socket_call(KILONS_SYS_SOCKETPAIR,AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,PTR(fd),0));
        assert(call(0,fd[1],PTR(dst),1)==-11);
        assert(call(1,fd[0],PTR(src),7)==7);
        assert(posix_socket_call(KILONS_SYS_RECV,fd[1],PTR(dst),4,MSG_PEEK,0)==4);
        assert(!posix_socket_call(KILONS_SYS_SHUTDOWN,fd[0],SHUT_WR,0,0,0));
        assert(call(0,fd[1],PTR(dst),10)==7 && !memcmp(src,dst,7));
        assert(call(0,fd[1],PTR(dst),1)==0);
        assert(call(1,fd[1],PTR(src),1)==1);
        assert(!call(3,fd[0],0,0));
        assert(call(1,fd[1],PTR(src),1)==-32);
        assert(!call(3,fd[1],0,0));
    }
    puts("vector I/O atomic failure, readiness and socketpair lifecycle PASS");
}

/* Pathname sockets keep the filesystem node after close. Backlog waits
 * must wake on accept or listener close, and accepted descriptors survive
 * closing the listener. */ 
static void unix_socket_test(void) {
    struct address { unsigned short family; char path[108]; };
    struct address addr={AF_UNIX,"/tmp/socket-test"}, out={0};
    unsigned length=sizeof out;
    char data[16]="payload",received[16]={0};
    reset_regions();
    region(&addr,sizeof addr,false);region(&out,sizeof out,true);
    region(&length,sizeof length,true);region(data,sizeof data,false);
    region(received,sizeof received,true);
    assert(posix_socket_call(KILONS_SYS_SOCKET,99,SOCK_STREAM,0,0,0)==-97);
    int server=posix_socket_call(KILONS_SYS_SOCKET,AF_UNIX,SOCK_STREAM,0,0,0);
    int client=posix_socket_call(KILONS_SYS_SOCKET,AF_UNIX,SOCK_STREAM,0,0,0);
    int second=posix_socket_call(KILONS_SYS_SOCKET,AF_UNIX,SOCK_STREAM,0,0,0);
    assert(server>=3 && client>=3 && second>=3);
    assert(posix_socket_call(KILONS_SYS_BIND,server,PTR(&addr),sizeof addr,0,0)==0);
    assert(posix_socket_call(KILONS_SYS_BIND,second,PTR(&addr),sizeof addr,0,0)==-98);
    assert(!posix_socket_call(KILONS_SYS_LISTEN,server,1,0,0,0));
    assert(posix_socket_call(KILONS_SYS_ACCEPT,server,0,0,0,0)==-11);
    assert(posix_io_should_wait(1,server,false,1));
    assert(!posix_socket_call(KILONS_SYS_CONNECT,client,PTR(&addr),sizeof addr,0,0));
    assert(!posix_io_should_wait(1,server,false,1));
    assert(posix_socket_call(KILONS_SYS_CONNECT,second,PTR(&addr),sizeof addr,0,0)==-11);
    assert(posix_io_should_wait(1,second,true,1));
    int accepted=posix_socket_call(KILONS_SYS_ACCEPT4,server,PTR(&out),PTR(&length),
                                   SOCK_CLOEXEC|SOCK_NONBLOCK,0);
    assert(accepted>=3 && length==2 && out.family==AF_UNIX);
    assert(call(72,accepted,1,0)==1 && call(72,accepted,3,0)==04002);
    assert(!posix_io_should_wait(1,second,true,1));
    assert(!posix_socket_call(KILONS_SYS_CONNECT,second,PTR(&addr),sizeof addr,0,0));
    length=5;
    assert(!posix_socket_call(KILONS_SYS_GETPEERNAME,client,PTR(&out),PTR(&length),0,0));
    assert(length==strlen(addr.path)+3 && out.family==AF_UNIX && !memcmp(out.path,"/tm",3));
    assert(call(1,client,PTR(data),7)==7);
    assert(posix_socket_call(KILONS_SYS_RECV,accepted,PTR(received),7,MSG_PEEK,0)==7);
    assert(call(0,accepted,PTR(received),7)==7 && !memcmp(data,received,7));
    assert(posix_task_clone(1,2));
    assert(!call(3,client,0,0));
    posix_task_discard(2);
    assert(call(0,accepted,PTR(received),1)==0);
    /* Closing the listener drops the queued peer and wakes the client. */
    assert(!call(3,server,0,0));
    assert(call(1,second,PTR(data),1)==-32);
    assert(!call(3,accepted,0,0) && !call(3,second,0,0));
    assert(!call(87,PTR(&addr.path),0,0));
    /* Closing and unlinking a bound name allows a fresh bind. */
    for(unsigned i=0;i<140;i++) {
        int fd=posix_socket_call(KILONS_SYS_SOCKET,AF_UNIX,SOCK_STREAM,0,0,0);
        assert(fd>=3);
        assert(!posix_socket_call(KILONS_SYS_BIND,fd,PTR(&addr),sizeof addr,0,0));
        assert(!call(3,fd,0,0) && !call(87,PTR(&addr.path),0,0));
    }
    puts("AF_UNIX pathname, backlog, accept4, peer names, shutdown and reuse PASS");
}

/* Exercise IPv4 byte order, TCP backlog and datagram boundaries through
 * the same syscall entry points used by the guest libc. */
static void ipv4_socket_test(void) {
    struct addr {unsigned short family;unsigned char port[2],ip[4],pad[8];};
    struct addr tcp={AF_INET,{0x12,0x34},{127,0,0,1},{0}};
    struct addr udp={AF_INET,{0x23,0x45},{127,0,0,1},{0}},out={0};
    unsigned length=sizeof out;
    char data[16]="datagram",received[16]={0};
    reset_regions();
    region(&tcp,sizeof tcp,false);region(&udp,sizeof udp,false);
    region(&out,sizeof out,true);region(&length,sizeof length,true);
    region(data,sizeof data,false);region(received,sizeof received,true);
    int server=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_STREAM,IPPROTO_TCP,0,0);
    int client=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_STREAM,0,0,0);
    int duplicate=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_STREAM,0,0,0);
    assert(server>=3 && client>=3 && duplicate>=3);
    assert(!posix_socket_call(KILONS_SYS_BIND,server,PTR(&tcp),sizeof tcp,0,0));
    assert(posix_socket_call(KILONS_SYS_BIND,duplicate,PTR(&tcp),sizeof tcp,0,0)==-98);
    assert(!posix_socket_call(KILONS_SYS_LISTEN,server,1,0,0,0));
    assert(!posix_socket_call(KILONS_SYS_CONNECT,client,PTR(&tcp),sizeof tcp,0,0));
    assert(posix_socket_call(KILONS_SYS_CONNECT,duplicate,PTR(&tcp),sizeof tcp,0,0)==-11);
    assert(posix_io_should_wait(1,duplicate,true,1));
    int accepted=posix_socket_call(KILONS_SYS_ACCEPT4,server,PTR(&out),PTR(&length),SOCK_NONBLOCK,0);
    assert(accepted>=3 && length==16 && out.family==AF_INET && out.ip[0]==127 && out.port[0]>=0xc0);
    assert(!posix_socket_call(KILONS_SYS_CONNECT,duplicate,PTR(&tcp),sizeof tcp,0,0));
    length=sizeof out;
    assert(!posix_socket_call(KILONS_SYS_GETPEERNAME,client,PTR(&out),PTR(&length),0,0));
    assert(out.port[0]==0x12 && out.port[1]==0x34);
    assert(call(1,client,PTR(data),8)==8 && call(0,accepted,PTR(received),8)==8);
    assert(!memcmp(data,received,8));
    assert(!call(3,server,0,0) && !call(3,client,0,0));
    assert(!call(3,accepted,0,0) && !call(3,duplicate,0,0));
    int receiver=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_DGRAM,IPPROTO_UDP,0,0);
    int sender=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_DGRAM,0,0,0);
    assert(receiver>=3 && sender>=3);
    assert(!posix_socket_call(KILONS_SYS_BIND,receiver,PTR(&udp),sizeof udp,0,0));
    assert(posix_socket_message(KILONS_SYS_SEND,sender,PTR(data),8,0,PTR(&udp),sizeof udp)==8);
    assert(posix_socket_message(KILONS_SYS_SEND,sender,PTR(data),3,0,PTR(&udp),sizeof udp)==3);
    length=sizeof out;
    assert(posix_socket_message(KILONS_SYS_RECV,receiver,PTR(received),2,MSG_PEEK,PTR(&out),PTR(&length))==2);
    assert(out.family==AF_INET && out.ip[0]==127 && length==16);
    assert(posix_socket_message(KILONS_SYS_RECV,receiver,PTR(received),2,0,0,0)==2);
    assert(posix_socket_message(KILONS_SYS_RECV,receiver,PTR(received),16,0,0,0)==3);
    assert(posix_socket_message(KILONS_SYS_RECV,receiver,PTR(received),1,0,0,0)==-11);
    assert(!posix_socket_call(KILONS_SYS_CONNECT,sender,PTR(&udp),sizeof udp,0,0));
    assert(posix_socket_message(KILONS_SYS_SEND,sender,0,0,0,0,0)==0);
    struct pollfd poll={receiver,POLLIN,0};
    assert(posix_poll(1,&poll,1,false)==1 && (poll.revents&POLLIN));
    assert(posix_socket_message(KILONS_SYS_RECV,receiver,0,0,0,0,0)==0);
    static char large[8192],copy[8192];
    for(size_t i=0;i<sizeof large;i++)large[i]=(char)(i*17U);
    region(large,sizeof large,false);region(copy,sizeof copy,true);
    assert(posix_socket_message(KILONS_SYS_SEND,sender,PTR(large),sizeof large,0,0,0)==(long)sizeof large);
    assert(posix_socket_message(KILONS_SYS_RECV,receiver,PTR(copy),sizeof copy,0,0,0)==(long)sizeof copy);
    assert(!memcmp(large,copy,sizeof large));
    assert(!call(3,receiver,0,0) && !call(3,sender,0,0));
    puts("IPv4 loopback TCP/UDP, backlog, datagram boundaries and names PASS");
}

/* Exercise the actual POSIX descriptor layer and protocol stack together.
 * The device is polled like the boot driver; traffic to our own configured
 * address traverses Ethernet/IP/TCP or UDP processing in the stack. */
static uint8_t transmitted[NET_FRAME_MAX];
static size_t transmitted_size;
static int network_transmit(void *context,const uint8_t *frame,size_t length) {
    (void)context;
    assert(length<=sizeof transmitted);
    memcpy(transmitted,frame,length);transmitted_size=length;
    return 0;
}
static void network_put16(uint8_t *p,unsigned v) {p[0]=(uint8_t)(v>>8);p[1]=(uint8_t)v;}
static unsigned network_get16(const uint8_t *p) {return (unsigned)p[0]*256U+p[1];}
static uint16_t network_checksum(const uint8_t *p,size_t size) {
    uint32_t sum=0;
    while(size>=2){sum+=network_get16(p);p+=2;size-=2;}
    if(size)sum+=(uint32_t)*p<<8;
    while(sum>>16)sum=(sum&65535U)+(sum>>16);
    return (uint16_t)~sum;
}
static void network_peer_arp(void) {
    uint8_t f[60]={2,0,0,0,0,1, 2,0,0,0,0,2, 8,6};
    network_put16(f+14,1);network_put16(f+16,0x800);
    f[18]=6;f[19]=4;network_put16(f+20,2);
    memcpy(f+22,f+6,6);memcpy(f+28,(uint8_t[]){10,0,2,2},4);
    memcpy(f+32,f,6);memcpy(f+38,(uint8_t[]){10,0,2,15},4);
    net_receive(f,sizeof f);
}
static void network_peer_udp(unsigned port) {
    uint8_t f[60]={2,0,0,0,0,1, 2,0,0,0,0,2, 8,0};
    uint8_t *ip=f+14,*udp=ip+20;
    ip[0]=0x45;network_put16(ip+2,32);ip[8]=64;ip[9]=17;
    memcpy(ip+12,(uint8_t[]){10,0,2,2,10,0,2,15},8);
    network_put16(ip+10,network_checksum(ip,20));
    network_put16(udp,3333);network_put16(udp+2,port);network_put16(udp+4,12);
    memcpy(udp+8,"peer",4); /* IPv4 UDP checksum is optional. */
    net_receive(f,sizeof f);
}
static void posix_network_test(void) {
    struct net_device device={{2,0,0,0,0,1},network_transmit,NULL,NULL};
    struct net_config config={NET_IPV4(10,0,2,15),NET_IPV4(255,255,255,0),
                              NET_IPV4(10,0,2,2),NET_IPV4(10,0,2,3)};
    struct addr {unsigned short family;unsigned char port[2],ip[4],pad[8];};
    struct addr tcp={AF_INET,{0x20,0x01},{10,0,2,15},{0}};
    struct addr udp={AF_INET,{0x20,0x02},{10,0,2,15},{0}},out={0};
    unsigned length=sizeof out;
    char message[16]="network",received[16]={0};
    assert(!net_init(&device,0));net_config_set(&config);
    reset_regions();
    region(&tcp,sizeof tcp,false);region(&udp,sizeof udp,false);
    region(&out,sizeof out,true);region(&length,sizeof length,true);
    region(message,sizeof message,false);region(received,sizeof received,true);
    int server=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_STREAM,IPPROTO_TCP,0,0);
    int client=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_STREAM,0,0,0);
    assert(server>=3 && client>=3);
    assert(!posix_socket_call(KILONS_SYS_BIND,server,PTR(&tcp),sizeof tcp,0,0));
    assert(!posix_socket_call(KILONS_SYS_LISTEN,server,4,0,0,0));
    assert(posix_socket_call(KILONS_SYS_CONNECT,client,PTR(&tcp),sizeof tcp,0,0)==-11);
    assert(posix_io_should_wait(1,client,true,1));
    for(unsigned tick=1;tick<=5;tick++)net_poll(tick);
    assert(!posix_io_should_wait(1,client,true,1));
    assert(!posix_socket_call(KILONS_SYS_CONNECT,client,PTR(&tcp),sizeof tcp,0,0));
    int accepted=posix_socket_call(KILONS_SYS_ACCEPT,server,PTR(&out),PTR(&length),0,0);
    assert(accepted>=3 && out.family==AF_INET && out.ip[0]==10 && out.ip[3]==15);
    assert(call(1,client,PTR(message),7)==7);
    for(unsigned tick=6;tick<=10;tick++)net_poll(tick);
    struct pollfd poll={accepted,POLLIN,0};
    assert(posix_poll(1,&poll,1,false)==1 && (poll.revents&POLLIN));
    assert(call(0,accepted,PTR(received),sizeof received)==7 && !memcmp(message,received,7));
    assert(!call(3,accepted,0,0) && !call(3,client,0,0) && !call(3,server,0,0));
    int receiver=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_DGRAM,0,0,0);
    int sender=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_DGRAM,0,0,0);
    assert(receiver>=3 && sender>=3);
    assert(!posix_socket_call(KILONS_SYS_BIND,receiver,PTR(&udp),sizeof udp,0,0));
    assert(posix_socket_message(KILONS_SYS_SEND,sender,PTR(message),7,0,PTR(&udp),sizeof udp)==7);
    for(unsigned tick=11;tick<=15;tick++)net_poll(tick);
    length=sizeof out;
    assert(posix_socket_message(KILONS_SYS_RECV,receiver,PTR(received),sizeof received,
                                MSG_PEEK,PTR(&out),PTR(&length))==7);
    assert(out.ip[0]==10 && out.ip[3]==15 && length==16);
    assert(posix_socket_message(KILONS_SYS_RECV,receiver,PTR(received),sizeof received,0,0,0)==7);
    assert(!memcmp(message,received,7));
    struct addr gateway={AF_INET,{0x0d,0x05},{10,0,2,2},{0}};
    region(&gateway,sizeof gateway,false);
    transmitted_size=0;
    assert(posix_socket_message(KILONS_SYS_SEND,receiver,PTR(message),7,0,PTR(&gateway),sizeof gateway)==7);
    assert(transmitted_size>=42 && network_get16(transmitted+12)==0x806);
    network_peer_arp();net_poll(16);
    assert(transmitted_size>=49 && network_get16(transmitted+12)==0x800);
    assert(transmitted[23]==17 && network_get16(transmitted+34)==0x2002 &&
           network_get16(transmitted+36)==3333 && !memcmp(transmitted+42,message,7));
    network_peer_udp(0x2002);
    length=sizeof out;
    assert(posix_socket_message(KILONS_SYS_RECV,receiver,PTR(received),sizeof received,0,
                                PTR(&out),PTR(&length))==4);
    assert(!memcmp(received,"peer",4) && out.ip[3]==2 && out.port[0]==0x0d && out.port[1]==0x05);
    assert(!call(3,receiver,0,0) && !call(3,sender,0,0));
    struct addr missing={AF_INET,{0x20,0x03},{10,0,2,15},{0}};
    int error=0;unsigned error_size=sizeof error;
    region(&missing,sizeof missing,false);region(&error,sizeof error,true);
    region(&error_size,sizeof error_size,true);
    int datagram=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_DGRAM|SOCK_NONBLOCK,0,0,0);
    assert(datagram>=3 && !posix_socket_call(KILONS_SYS_CONNECT,datagram,PTR(&missing),sizeof missing,0,0));
    assert(posix_socket_message(KILONS_SYS_SEND,datagram,PTR(message),7,0,0,0)==7);
    for(unsigned tick=17;tick<=20;tick++)net_poll(tick);
    assert(!posix_socket_message(KILONS_SYS_GETSOCKOPT,datagram,SOL_SOCKET,SO_ERROR,
                                PTR(&error),PTR(&error_size),0) && error==111);
    assert(!posix_socket_message(KILONS_SYS_GETSOCKOPT,datagram,SOL_SOCKET,SO_ERROR,
                                PTR(&error),PTR(&error_size),0) && error==0);
    assert(!call(3,datagram,0,0));
    int nonblock=posix_socket_call(KILONS_SYS_SOCKET,AF_INET,SOCK_STREAM|SOCK_NONBLOCK,0,0,0);
    assert(nonblock>=3);
    assert(posix_socket_call(KILONS_SYS_CONNECT,nonblock,PTR(&missing),sizeof missing,0,0)==-115);
    for(unsigned tick=21;tick<=24;tick++)net_poll(tick);
    poll=(struct pollfd){nonblock,POLLOUT,0};
    assert(posix_poll(1,&poll,1,false)==1 && (poll.revents&POLLERR));
    assert(!posix_socket_message(KILONS_SYS_GETSOCKOPT,nonblock,SOL_SOCKET,SO_ERROR,
                                PTR(&error),PTR(&error_size),0) && error==111);
    assert(!posix_socket_message(KILONS_SYS_GETSOCKOPT,nonblock,SOL_SOCKET,SO_ERROR,
                                PTR(&error),PTR(&error_size),0) && error==0);
    assert(!call(3,nonblock,0,0));
    puts("POSIX TCP/UDP through polled IPv4 stack PASS");
}

/* Force the last VFS descriptor retain in posix_task_clone() to fail after
 * earlier file, pipe and CWD references have been copied. */
static void clone_failure_rollback_test(void) {
    static const char directory[]="/tmp/clone-rollback";
    static const char first_path[]="/tmp/clone-rollback/first";
    static const char last_path[]="/tmp/clone-rollback/last";
    static const char tmp[]="/tmp";
    static const char first_name[]="first";
    static const char last_name[]="last";
    int ends[2]={-1,-1};
    char byte='x';
    reset_regions();
    region(directory,sizeof directory,false);
    region(first_path,sizeof first_path,false);
    region(last_path,sizeof last_path,false);
    region(tmp,sizeof tmp,false);
    region(first_name,sizeof first_name,false);
    region(last_name,sizeof last_name,false);
    region(ends,sizeof ends,true);
    region(&byte,sizeof byte,false);
    assert(call(83,PTR(directory),0700,0)==0);
    assert(call(80,PTR(directory),0,0)==0);
    int first=(int)call(2,PTR(first_name),O_CREAT|O_EXCL|O_RDWR,0600);
    assert(first>=3);
    assert(call(22,PTR(ends),0,0)==0);
    int last=(int)call(2,PTR(last_name),O_CREAT|O_EXCL|O_RDWR,0600);
    assert(last>ends[1]);
    int first_backend=posix_exec_backend(first);
    int last_backend=posix_exec_backend(last);
    assert(first_backend>=3 && last_backend>=3);

    unsigned retained=0;
    while(vfs_retain(last_backend)==0)retained++;
    assert(retained==65534U);
    assert(!posix_task_clone(1,2));
    /* Earlier file, pipe and CWD references, and the task slot, roll back. */
    assert(vfs_last_reference(first_backend));
    for(unsigned i=0;i<retained;i++)assert(vfs_close(last_backend)==0);
    assert(vfs_last_reference(last_backend));

    assert(call(3,ends[0],0,0)==0);
    assert(call(1,ends[1],PTR(&byte),1)==-32); /* no leaked clone reader */
    assert(call(3,ends[1],0,0)==0);
    assert(call(3,first,0,0)==0 && call(3,last,0,0)==0);
    assert(call(80,PTR(tmp),0,0)==0);
    assert(call(87,PTR(first_path),0,0)==0);
    assert(call(87,PTR(last_path),0,0)==0);
    assert(call(84,PTR(directory),0,0)==0); /* no leaked clone CWD ref */
    assert(posix_task_begin(2)); /* failed clone left its slot reusable */
    posix_task_discard(2);
    posix_task_activate(1);
}

static void file_limit_test(void) {
    const char path[]="/tmp/file-limit";
    char data[]="abcdefgh",out[8]={0};
    struct kilons_rlimit original,limit;
    reset_regions();
    region(path,sizeof path,false);
    region(data,sizeof data,false);
    region(out,sizeof out,true);
    region(&original,sizeof original,true);
    region(&limit,sizeof limit,true);
    assert(call(KILONS_SYS_GETRLIMIT,KILONS_RLIMIT_FSIZE,PTR(&original),0)==0);
    assert(original.cur==UINT64_MAX && original.max==UINT64_MAX);
    limit=(struct kilons_rlimit){5,UINT64_MAX};
    assert(call(KILONS_SYS_SETRLIMIT,KILONS_RLIMIT_FSIZE,PTR(&limit),0)==0);
    int fd=(int)call(2,PTR(path),0100|2,0600);
    assert(fd>=3);
    assert(call(1,fd,PTR(data),3)==3);
    assert(call(1,fd,PTR(data+3),4)==2);
    assert(call(1,fd,PTR(data),1)==-27);
    assert(call(77,fd,6,0)==-27);
    assert(call(76,PTR(path),6,0)==-27);
    assert(call(77,fd,2,0)==0);
    assert(call(8,fd,0,0)==0);
    assert(call(0,fd,PTR(out),sizeof out)==2 && !memcmp(out,"ab",2));
    /* The limit is inherited and does not apply to pipes. */
    assert(posix_task_clone(1,2));
    posix_task_activate(2);
    assert(call(KILONS_SYS_GETRLIMIT,KILONS_RLIMIT_FSIZE,PTR(&limit),0)==0);
    assert(limit.cur==5);
    assert(call(8,fd,5,0)==5 && call(1,fd,PTR(data),1)==-27);
    int pipefd[2];region(pipefd,sizeof pipefd,true);
    assert(call(22,PTR(pipefd),0,0)==0);
    assert(call(1,pipefd[1],PTR(data),sizeof data)==sizeof data);
    assert(call(3,pipefd[0],0,0)==0 && call(3,pipefd[1],0,0)==0);
    posix_task_end();posix_task_activate(1);
    assert(call(KILONS_SYS_SETRLIMIT,KILONS_RLIMIT_FSIZE,PTR(&original),0)==0);
    assert(call(3,fd,0,0)==0 && call(87,PTR(path),0,0)==0);
    reset_regions();
}

int main(void) {
    assert(process_create_child(1,0) && process_start(1));
    process_set_reaper(1);
    assert(process_create_child(2,1));
    ramfs_init();vfs_init();assert(posix_task_begin(1));
    terminal_test();
    fifo_test();
    reset_regions();
    assert(call(1,1,0x1234,3)==-14); /* EFAULT */
    assert(call(0,0,0x1234,1)==-14);
    assert(call(1,1,0,0)==0); /* zero bytes require no user mapping */
    assert(call(2,0x1234,0,0)==-14);
    assert(call(22,0x1234,0,0)==-14);
    assert(call(74,1,0,0)==-22); /* fsync(stdout) is not a success */
    assert(call(228,1,0x1234,0)==-14);
    assert(call(4,0x1234,0x5678,0)==-14);
    char bad[256];memset(bad,'Z',sizeof bad);
    region(bad,sizeof bad,false);
    assert(call(2,PTR(bad),0,0)==-36); /* unterminated path */
    int descriptors[2]={-1,-1};
    region(descriptors,sizeof descriptors,true);
    for(unsigned i=0;i<4;i++) {
        assert(call(22,PTR(descriptors),0,0)==0);
        assert(descriptors[0]>=3 && descriptors[1]>=3);
        assert(call(74,descriptors[1],0,0)==-22);
        /* Invalid copy-out must never allocate a pipe. */
        assert(call(22,0x1234,0,0)==-14);
        assert(call(3,descriptors[0],0,0)==0);
        assert(call(3,descriptors[1],0,0)==0);
    }
    /* Bounded FIFO: wraparound, full/empty behavior, inherited references,
     * dup-close lifetime, EOF and EPIPE. Avoid treating EAGAIN as blocking. */
    char pipe_data[4096],pipe_back[4096];
    for(unsigned i=0;i<4096;i++)pipe_data[i]=(char)(i%251);
    memset(pipe_back,0,sizeof pipe_back);
    region(pipe_data,sizeof pipe_data,false);
    region(pipe_back,sizeof pipe_back,true);
    assert(call(22,PTR(descriptors),0,0)==0);
    int rd=descriptors[0],wr=descriptors[1];
    assert(posix_io_should_wait(1,rd,false,1));
    int alias=(int)call(32,rd,0,0);
    assert(call(72,alias,4,04000)==0 && call(72,rd,3,0)==04000);
    assert(!posix_io_should_wait(1,rd,false,1));
    assert(call(72,rd,4,0)==0 && call(3,alias,0,0)==0);
    assert(call(0,rd,PTR(pipe_back),1)==-11);  /* empty, writer alive */
    assert(call(1,wr,PTR(pipe_data),4096)==4096);
    assert(call(1,wr,PTR(pipe_data),1)==-11); /* internal retry condition */
    assert(posix_io_should_wait(1,wr,true,1));
    assert(!posix_io_should_wait(1,rd,false,1));
    assert(call(0,rd,PTR(pipe_back),333)==333);
    assert(memcmp(pipe_back,pipe_data,333)==0);
    assert(call(1,wr,PTR(pipe_data),333)==333); /* wrap FIFO tail */
    memset(pipe_back,0,sizeof pipe_back);
    assert(call(0,rd,PTR(pipe_back),4096)==4096);
    assert(memcmp(pipe_back,pipe_data+333,3763)==0);
    assert(memcmp(pipe_back+3763,pipe_data,333)==0);
    /* A small nonblocking write must be ALL or NOTHING (PIPE_BUF):
     * 4022 bytes buffered, room=74, write(100) returns EAGAIN. */
    assert(call(1,wr,PTR(pipe_data),4022)==4022);
    assert(call(1,wr,PTR(pipe_data),100)==-11);
    assert(call(0,rd,PTR(pipe_back),4096)==4022);
    assert(memcmp(pipe_back,pipe_data,4022)==0);
    /* PIPE_BUF atomicity also applies when one userspace write crosses a
     * page boundary. Previously page-wise write() could commit the first
     * fragment and return a short count. */
    char across[8192] __attribute__((aligned(4096)));
    memset(across,'Q',sizeof across);
    region(across,sizeof across,false);
    assert(call(1,wr,PTR(pipe_data),4062)==4062);
    assert(call(1,wr,PTR(across+4096-24),64)==-11);
    assert(call(0,rd,PTR(pipe_back),4096)==4062);
    assert(memcmp(pipe_back,pipe_data,4062)==0);
    assert(call(1,wr,PTR(across+4096-24),64)==64);
    assert(call(0,rd,PTR(pipe_back),64)==64);
    for(unsigned i=0;i<64;i++)assert(pipe_back[i]=='Q');
    /* A large write may start with a small page fragment. */
    assert(call(1,wr,PTR(pipe_data),4072)==4072);
    assert(call(1,wr,PTR(across+4096-64),4097)==24);
    assert(call(0,rd,PTR(pipe_back),4096)==4096);
    /* Unmapped second page: fail before writing even the first fragment. */
    reset_regions();
    region(across,4096,false);
    region(pipe_back,sizeof pipe_back,true);
    assert(call(1,wr,PTR(across+4096-24),64)==-14);
    assert(call(0,rd,PTR(pipe_back),1)==-11);
    reset_regions();
    region(pipe_data,sizeof pipe_data,false);
    region(pipe_back,sizeof pipe_back,true);
    region(descriptors,sizeof descriptors,true);
    int borrowed=(int)call(32,wr,0,0);
    assert(borrowed>=0);
    assert(posix_task_clone(1,2));
    assert(call(3,wr,0,0)==0);
    assert(call(3,borrowed,0,0)==0);
    assert(call(0,rd,PTR(pipe_back),1)==-11); /* child writer lives */
    posix_task_activate(2);
    assert(call(3,rd,0,0)==0); /* inherited reader */
    assert(call(3,wr,0,0)==0);
    assert(call(3,borrowed,0,0)==0);
    posix_task_end();
    posix_task_activate(1);
    assert(call(0,rd,PTR(pipe_back),1)==0); /* no writers -> EOF */
    assert(call(3,rd,0,0)==0);
    /* EPIPE must not be confused with a full FIFO. */
    assert(call(22,PTR(descriptors),0,0)==0);
    rd=descriptors[0];wr=descriptors[1];
    assert(call(3,rd,0,0)==0);
    assert(call(1,wr,PTR(pipe_data),1)==-32);
    assert(call(3,wr,0,0)==0);
    reset_regions();
    const char path[]="/tmp/p0-syscalls";
    region(path,sizeof path,false);
    int fd=(int)call(2,PTR(path),0100|2,0600);
    assert(fd>=3);
    assert(call(1,fd,0x1234,4)==-14);
    assert(call(0,fd,0x1234,4)==-14);
    /* User I/O longer than one page must no longer be rejected as EINVAL.
     * The fixture validates exact ranges: later unmapped bytes return the
     * bytes already transferred rather than erasing prior progress. */
    char data[8192] __attribute__((aligned(4096)));
    char copy[8192] __attribute__((aligned(4096)));
    for(unsigned j=0;j<sizeof data;j++)data[j]=(char)(j&127);
    memset(copy,0,sizeof copy);
    region(data,sizeof data,false);
    region(copy,sizeof copy,true);
    assert(call(1,fd,PTR(data),sizeof data)==(long)sizeof data);
    assert(call(8,fd,0,0)==0);
    assert(call(0,fd,PTR(copy),sizeof copy)==(long)sizeof copy);
    assert(memcmp(data,copy,sizeof data)==0);
    assert(call(8,fd,0,0)==0);
    /* Allow only the first page of a longer request. */
    reset_regions();
    region(data,4096,false);
    region(copy,4096,true);
    assert(call(1,fd,PTR(data),8192)==4096);
    assert(call(8,fd,0,0)==0);
    assert(call(0,fd,PTR(copy),8192)==4096);
    reset_regions();
    region(path,sizeof path,false);
    region(data,sizeof data,false);
    assert(call(1,fd,PTR(data),UINT64_MAX)==-22);
    /* Sparse RAMFS accepts large offsets, while the file-size bound must
     * still report ENOSPC rather than a false zero-byte success. */
    assert(call(77,fd,0,0)==0);
    assert(call(8,fd,RAMFS_FILE_CAPACITY-1,0)==RAMFS_FILE_CAPACITY-1);
    assert(call(1,fd,PTR(data),1)==1);
    assert(call(1,fd,PTR(data),1)==-28);
    assert(call(77,fd,0,0)==0);
    assert(call(8,fd,0,0)==0);
    reset_regions();
    region(path,sizeof path,false);
    assert(call(72,fd,1,0)==0);
    assert(call(72,fd,2,1)==0);
    assert(call(72,fd,1,0)==1);
    int another=(int)call(72,fd,1030,10);
    assert(another>=10 && call(72,another,1,0)==1);
    /* Child gets inherited descriptions but its own descriptor flags. */
    assert(posix_task_clone(1,2));
    posix_task_activate(2);
    assert(call(72,fd,1,0)==1 && call(72,another,1,0)==1);
    posix_task_exec_close(2);
    assert(call(3,fd,0,0)==-9 && call(3,another,0,0)==-9);
    posix_task_end();
    posix_task_activate(1);
    assert(call(72,fd,1,0)==1 && call(72,another,1,0)==1);
    int target=(int)call(32,fd,0,0);
    assert(target>=3 && call(72,target,1,0)==0);
    assert(call(33,fd,target,0)==target);
    assert(call(72,target,1,0)==0);
    assert(call(33,fd,fd,0)==fd); /* dup2 self is a no-op */
    assert(call(33,fd,123456,0)==-9);
    assert(call(72,fd,0,999)==-22);
    assert(call(72,fd,4,~0ULL)==-22);
    assert(call(3,target,0,0)==0);
    assert(call(3,another,0,0)==0);
    assert(call(3,fd,0,0)==0);
    /* A file once closed in all processes cannot be addressed via stale fd. */
    assert(call(1,fd,PTR(path),1)==-9);
    /* A lowered soft limit affects new descriptors without closing old ones. */
    struct kilons_rlimit original,limited;
    region(&original,sizeof original,true);
    assert(call(KILONS_SYS_GETRLIMIT,KILONS_RLIMIT_NOFILE,PTR(&original),0)==0);
    assert(original.cur==KILONS_OPEN_DEFAULT && original.max==KILONS_OPEN_MAX);
    limited=(struct kilons_rlimit){24,original.max};
    region(&limited,sizeof limited,false);
    assert(call(KILONS_SYS_SETRLIMIT,KILONS_RLIMIT_NOFILE,PTR(&limited),0)==0);
    int open_fds[21];
    for(unsigned i=0;i<21;i++) {
        open_fds[i]=(int)call(2,PTR(path),0100|2,0600);
        assert(open_fds[i]>=3);
    }
    assert(call(2,PTR(path),2,0)==-24);
    for(unsigned i=0;i<21;i++)assert(call(3,open_fds[i],0,0)==0);
    assert(call(KILONS_SYS_SETRLIMIT,KILONS_RLIMIT_NOFILE,PTR(&original),0)==0);
    limited=(struct kilons_rlimit){2,1};
    assert(call(KILONS_SYS_SETRLIMIT,KILONS_RLIMIT_NOFILE,PTR(&limited),0)==-22);
    assert(call(KILONS_SYS_GETRLIMIT,99,PTR(&original),0)==-22);
    /* Sparse dup2 expands the table, and clone retains high-numbered FDs. */
    limited=(struct kilons_rlimit){1024,1024};
    assert(call(KILONS_SYS_SETRLIMIT,KILONS_RLIMIT_NOFILE,PTR(&limited),0)==0);
    fd=(int)call(2,PTR(path),2,0);assert(fd>=3);
    assert(call(33,fd,1000,0)==1000);
    assert(posix_task_clone(1,2));
    posix_task_activate(2);
    assert(call(72,1000,1,0)==0 && call(3,1000,0,0)==0);
    posix_task_end();posix_task_activate(1);
    assert(call(72,1000,1,0)==0 && call(3,1000,0,0)==0);
    assert(call(3,fd,0,0)==0);
    assert(call(3,0,0,0)==0);
    assert(call(2,PTR(path),0,0)==0);
    /* fd 0 now refers to a regular file, even though it began as a tty. */
    assert(call(KILONS_SYS_TTY,0,KILONS_TCDRAIN,0)==-25);
    _Alignas(8) unsigned char output[sizeof(struct dirent)+1];
    region(output,sizeof output,true);
    assert(call(5,0,PTR(output+1),0)==0);
    assert(call(228,1,PTR(output+1),0)==0);
    assert(call(22,PTR(output+1),0,0)==0);
    memcpy(descriptors,output+1,sizeof descriptors);
    assert(call(3,descriptors[0],0,0)==0 && call(3,descriptors[1],0,0)==0);
    const char dir[]="/tmp";
    region(dir,sizeof dir,false);
    memset(output,0xab,sizeof output);
    for(unsigned nr=400;nr<=408;nr++)assert(call(nr,0,0,0)==-38);
    int directory=(int)call(2,PTR(dir),0,0);assert(directory>=0);
    assert(call(0,directory,PTR(output+1),sizeof(struct dirent))==(long)sizeof(struct dirent));
    struct dirent copied;memcpy(&copied,output+1,sizeof copied);
    assert(copied.d_ino && strcmp(copied.d_name,"p0-syscalls")==0);
    for(size_t i=strlen(copied.d_name)+1;i<sizeof copied.d_name;i++)assert(!copied.d_name[i]);
    assert(call(0,directory,PTR(output+1),sizeof copied)==0);
    assert(call(3,directory,0,0)==0);
    assert(call(87,PTR(path),0,0)==0);
    clone_failure_rollback_test();
    vector_and_socket_test();
    unix_socket_test();
    ipv4_socket_test();
    posix_network_test();
    file_limit_test();
    posix_task_end();
    /* The task I/O table grows past the historical 16-slot boundary. */
    for(uint32_t pid=3;pid<48;pid++)assert(posix_task_begin(pid));
    for(uint32_t pid=3;pid<48;pid++)posix_task_discard(pid);
    assert(posix_task_begin(48));posix_task_end();
    puts("P0 syscall crossing-pages / partial I-O / FD + fork rollback / cloexec PASS");
    return 0;
}
