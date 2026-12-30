/* Run inside kilons to exercise the v0.6 interfaces through libc. */
#include <pthread.h>
#include <pty.h>
#include <termios.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include <netdb.h>
#include <arpa/inet.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

#define CHECK(expr) do { if (!(expr)) { \
    fprintf(stderr, "v06check: FAIL line %d: %s (errno %d)\n", __LINE__, #expr, errno); \
    return 1; \
} } while (0)

static pthread_mutex_t lock=PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t ready=PTHREAD_COND_INITIALIZER;
static pthread_key_t key;
static _Thread_local int tls_value=41;
static int started,shared,destructed;

static void destroy_value(void *value)
{
    if(value==(void *)&shared)destructed++;
}

static void *worker(void *argument)
{
    int valid=tls_value==41 && !pthread_getspecific(key) &&
              !pthread_setspecific(key,&shared);
    tls_value=73;
    if(pthread_mutex_lock(&lock))return NULL;
    if(valid)shared++;
    started=valid?1:-1;
    pthread_cond_signal(&ready);
    pthread_mutex_unlock(&lock);
    return argument;
}

static int threads(void)
{
    pthread_t thread;
    void *result=NULL;
    CHECK(!pthread_key_create(&key,destroy_value));
    CHECK(!pthread_mutex_lock(&lock));
    int rc=pthread_create(&thread,NULL,worker,&shared);
    if(rc){pthread_mutex_unlock(&lock);CHECK(!rc);}
    while(!started)CHECK(!pthread_cond_wait(&ready,&lock));
    CHECK(!pthread_mutex_unlock(&lock));
    CHECK(!pthread_join(thread,&result));
    CHECK(started==1 && result==&shared && shared==1 && tls_value==41 && destructed==1);
    CHECK(!pthread_key_delete(key));
    CHECK(!pthread_cond_destroy(&ready) && !pthread_mutex_destroy(&lock));
    puts("v06check: pthread / TLS / condition / destructor PASS");
    return 0;
}

static int pty_test(void)
{
    int master,slave;
    struct winsize size={.ws_row=32,.ws_col=100},readback={0};
    struct termios attr;
    char data[8]={0};
    CHECK(!openpty(&master,&slave,NULL,NULL,&size));
    CHECK(!ioctl(slave,TIOCGWINSZ,&readback));
    CHECK(readback.ws_row==32 && readback.ws_col==100);
    CHECK(!tcgetattr(slave,&attr));
    attr.c_lflag=0;
    attr.c_cc[VMIN]=1;
    attr.c_cc[VTIME]=0;
    CHECK(!tcsetattr(slave,TCSANOW,&attr));
    CHECK(write(master,"abc",3)==3 && read(slave,data,3)==3 && !memcmp(data,"abc",3));
    CHECK(write(slave,"xyz",3)==3 && read(master,data,3)==3 && !memcmp(data,"xyz",3));
    CHECK(!close(slave) && !close(master));
    puts("v06check: PTY / termios / window size PASS");
    return 0;
}

static int rights_test(void)
{
    int pair[2],received=-1;
    char path[]="/tmp/v06check-XXXXXX",byte='K',out=0;
    int fd=mkstemp(path);
    CHECK(fd>=0 && !unlink(path));
    CHECK(write(fd,&byte,1)==1 && lseek(fd,0,SEEK_SET)==0);
    CHECK(!socketpair(AF_UNIX,SOCK_STREAM,0,pair));
    union { struct cmsghdr align; unsigned char bytes[CMSG_SPACE(sizeof(int))]; } control;
    memset(&control,0,sizeof control);
    struct iovec iov={&byte,1};
    struct msghdr msg={.msg_iov=&iov,.msg_iovlen=1,.msg_control=control.bytes,
                       .msg_controllen=sizeof control.bytes};
    struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
    CHECK(c!=NULL);
    c->cmsg_level=SOL_SOCKET;c->cmsg_type=SCM_RIGHTS;c->cmsg_len=CMSG_LEN(sizeof(int));
    memcpy(CMSG_DATA(c),&fd,sizeof fd);
    CHECK(sendmsg(pair[0],&msg,0)==1 && !close(fd));
    memset(&control,0,sizeof control);
    iov.iov_base=&out;
    CHECK(recvmsg(pair[1],&msg,MSG_CMSG_CLOEXEC)==1 && out=='K');
    c=CMSG_FIRSTHDR(&msg);
    CHECK(c && c->cmsg_level==SOL_SOCKET && c->cmsg_type==SCM_RIGHTS &&
          c->cmsg_len==CMSG_LEN(sizeof(int)) && !(msg.msg_flags&MSG_CTRUNC));
    memcpy(&received,CMSG_DATA(c),sizeof received);
    CHECK(received>=0 && (fcntl(received,F_GETFD)&FD_CLOEXEC));
    CHECK(read(received,&out,1)==1 && out=='K');
    CHECK(!close(received) && !close(pair[0]) && !close(pair[1]));
    puts("v06check: Unix SCM_RIGHTS / close-on-exec PASS");
    return 0;
}

static int resolver_test(void)
{
    struct addrinfo hints={0},*result=NULL;
    hints.ai_family=AF_INET;
    hints.ai_socktype=SOCK_STREAM;
    CHECK(!getaddrinfo("127.0.0.1","80",&hints,&result) && result);
    CHECK(result->ai_family==AF_INET && result->ai_addrlen==sizeof(struct sockaddr_in));
    const struct sockaddr_in *addr=(const struct sockaddr_in *)result->ai_addr;
    CHECK(ntohl(addr->sin_addr.s_addr)==INADDR_LOOPBACK && ntohs(addr->sin_port)==80);
    freeaddrinfo(result);
    puts("v06check: IPv4 address and service lookup PASS");
    return 0;
}

static int shared_memory_test(void)
{
    char name[64], value=0;
    const size_t length=256*1024, at=200000;
    CHECK(snprintf(name,sizeof name,"/v06check-%ld",(long)getpid())>0);
    int fd=shm_open(name,O_CREAT|O_EXCL|O_RDWR,0600);
    CHECK(fd>=0);
    int fdflags=fcntl(fd,F_GETFD);
    CHECK(fdflags>=0 && (fdflags&FD_CLOEXEC));
    CHECK(!ftruncate(fd,(off_t)length));
    int second=shm_open(name,O_RDWR,0);
    CHECK(second>=0);
    unsigned char *a=mmap(NULL,length,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    unsigned char *b=mmap(NULL,length,PROT_READ|PROT_WRITE,MAP_SHARED,second,0);
    CHECK(a!=MAP_FAILED && b!=MAP_FAILED);
    a[at]=42;
    CHECK(b[at]==42 && pread(second,&value,1,(off_t)at)==1 && value==42);
    CHECK(pwrite(second,"Z",1,4096)==1 && a[4096]=='Z');
    pid_t child=fork();
    CHECK(child>=0);
    if(!child) {
        b[at]=73;
        _exit(0);
    }
    int status=0;
    CHECK(waitpid(child,&status,0)==child && WIFEXITED(status) && !WEXITSTATUS(status));
    CHECK(a[at]==73);
    CHECK(!shm_unlink(name));
    CHECK(shm_open(name,O_RDWR,0)<0 && errno==ENOENT);
    CHECK(!ftruncate(fd,4097) && !ftruncate(fd,(off_t)length));
    CHECK(a[at]==0 && b[at]==0 && a[4096]=='Z');
    CHECK(!msync(a,length,MS_SYNC));
    CHECK(!munmap(b,length) && !munmap(a,length));
    CHECK(!close(second) && !close(fd));
    puts("v06check: shared memory / fork / file coherence PASS");
    return 0;
}

int main(void)
{
    if(threads() || pty_test() || rights_test() || resolver_test() ||
       shared_memory_test())return 1;
    puts("v06check: PASS");
    return 0;
}
