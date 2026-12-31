/* Run against the installed kilons kernel and libc, not a host shim. */
#include <stddef.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <fnmatch.h>
#include <fenv.h>
#include <float.h>
#include <math.h>
#include <setjmp.h>
#include <glob.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/resource.h>
#include <sys/times.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/uio.h>
#include <sys/time.h>
#include <sys/utsname.h>
#include <sys/wait.h>
#include <time.h>
#include <termios.h>
#include <unistd.h>

#define SHOW_LINE_I(n) #n
#define SHOW_LINE(n) SHOW_LINE_I(n)
#define CHECK(x) do {if(!(x)){ \
    static const char message[]="usercheck: FAIL line " SHOW_LINE(__LINE__) ": " #x "\n"; \
    int code=errno;write(2,message,sizeof message-1);dprintf(2,"errno %d\n",code);return 1; \
}}while(0)

static int status_of(pid_t child)
{
    int status;
    return child>0 && waitpid(child,&status,0)==child && WIFEXITED(status)?WEXITSTATUS(status):-1;
}

static int vector_io(void)
{
    int fds[2];
    CHECK(!pipe2(fds,O_NONBLOCK));
    struct iovec *full=calloc(IOV_MAX,sizeof *full);
    CHECK(full);
    char marker='X';
    full[IOV_MAX-1]=(struct iovec){&marker,1};
    CHECK(writev(fds[1],full,IOV_MAX)==1);
    marker=0;
    CHECK(readv(fds[0],full,IOV_MAX)==1 && marker=='X');
    free(full);
    struct pollfd p[]={{fds[0],POLLIN,0},{fds[1],POLLOUT,0},{-1,POLLIN,1},{OPEN_MAX,POLLIN,0}};
    CHECK(poll(p,4,0)==2 && !p[0].revents && p[1].revents==POLLOUT && !p[2].revents && p[3].revents==POLLNVAL);
    char data[PIPE_BUF],copy[PIPE_BUF];
    memset(data,'K',sizeof data);
    struct iovec src[]={{data,3},{NULL,0},{data+3,sizeof data-3}};
    CHECK(write(fds[1],"1",1)==1);
    CHECK(writev(fds[1],src,3)==-1 && errno==EAGAIN);
    CHECK(read(fds[0],copy,sizeof copy)==1 && copy[0]=='1');
    CHECK(writev(fds[1],src,3)==PIPE_BUF);
    CHECK(poll(p,2,0)==1 && p[0].revents==POLLIN && !p[1].revents);
    struct iovec dst[]={{copy,7},{copy+7,sizeof copy-7}};
    CHECK(readv(fds[0],dst,2)==PIPE_BUF && !memcmp(data,copy,PIPE_BUF));
    CHECK(!close(fds[1]));
    CHECK(poll(p,1,0)==1 && p[0].revents==POLLHUP);
    fd_set reads;
    FD_ZERO(&reads);FD_SET(fds[0],&reads);
    struct timeval tv={0};
    CHECK(select(fds[0]+1,&reads,NULL,NULL,&tv)==1 && FD_ISSET(fds[0],&reads));
    CHECK(readv(fds[0],dst,2)==0);
    CHECK(!close(fds[0]));
    CHECK(select(fds[0]+1,&reads,NULL,NULL,&tv)==-1 && errno==EBADF);
    CHECK(!pipe(fds));
    pid_t child=fork();
    if(child==0) {
        close(fds[0]);
        struct timespec delay={0,1000000};
        if(nanosleep(&delay,NULL))_exit(2);
        struct iovec v[]={{data,sizeof data},{data,sizeof data},{data,512}};
        _exit(writev(fds[1],v,3)==2*PIPE_BUF+512?0:3);
    }
    CHECK(child>0);
    close(fds[1]);
    p[0]=(struct pollfd){fds[0],POLLIN,0};
    CHECK(poll(p,1,2000)==1 && (p[0].revents&POLLIN));
    size_t total=0;
    ssize_t got;
    while((got=readv(fds[0],dst,2))>0) {
        CHECK(!memcmp(copy,data,(size_t)got));
        total+=(size_t)got;
    }
    CHECK(!got && total==2*PIPE_BUF+512 && !status_of(child));
    CHECK(!close(fds[0]));
    char file[]="/tmp/uio-XXXXXX";
    int fd=mkstemp(file);
    CHECK(fd>=0 && !unlink(file));
    CHECK(writev(fd,src,3)==PIPE_BUF);
    struct iovec update[]={{"xy",2},{"z",1}};
    CHECK(pwritev(fd,update,2,2)==3 && lseek(fd,0,SEEK_CUR)==PIPE_BUF);
    CHECK(preadv(fd,dst,2,0)==PIPE_BUF && !memcmp(copy,"KKxyzK",6));
    CHECK(lseek(fd,0,SEEK_CUR)==PIPE_BUF);
    close(fd);
    return 0;
}

static volatile sig_atomic_t received;
static void handler(int number){received=number;}

static int masks(void)
{
    struct timespec start,finish,short_wait={0,1000000};
    CHECK(!clock_gettime(CLOCK_MONOTONIC,&start));
    CHECK(!ppoll(NULL,0,&short_wait,NULL));
    CHECK(!clock_gettime(CLOCK_MONOTONIC,&finish));
    CHECK(finish.tv_sec>start.tv_sec || (finish.tv_sec==start.tv_sec && finish.tv_nsec>start.tv_nsec));
    sigset_t block,normal,now;
    received=0;
    sigemptyset(&block);
    sigaddset(&block,SIGUSR1);
    CHECK(signal(SIGUSR1,handler)!=SIG_ERR && !sigprocmask(SIG_BLOCK,&block,&normal));
    CHECK(!raise(SIGUSR1) && !received);
    CHECK(pselect(0,NULL,NULL,NULL,&short_wait,&normal)<0 && errno==EINTR && received==SIGUSR1);
    CHECK(!sigprocmask(SIG_SETMASK,NULL,&now) && sigismember(&now,SIGUSR1));
    CHECK(!ppoll(NULL,0,&short_wait,&normal));
    CHECK(!sigprocmask(SIG_SETMASK,NULL,&now) && sigismember(&now,SIGUSR1));
    received=0;
    pid_t child=fork();
    if(!child) {
        if(nanosleep(&short_wait,NULL)<0)_exit(2);
        _exit(kill(getppid(),SIGUSR1)<0);
    }
    CHECK(child>0);
    struct timespec bound={2,0};
    CHECK(ppoll(NULL,0,&bound,&normal)==-1 && errno==EINTR && received==SIGUSR1);
    CHECK(!status_of(child));
    CHECK(!sigprocmask(SIG_SETMASK,&normal,&now) && sigismember(&now,SIGUSR1));
    return 0;
}

static int timers(void)
{
    struct timespec deadline;
    CHECK(!clock_gettime(CLOCK_MONOTONIC,&deadline));
    deadline.tv_nsec+=1000000;
    if(deadline.tv_nsec>=1000000000L){deadline.tv_nsec-=1000000000L;deadline.tv_sec++;}
    CHECK(!clock_nanosleep(CLOCK_MONOTONIC,TIMER_ABSTIME,&deadline,NULL));
    sigset_t blocked,old;
    sigemptyset(&blocked);
    sigaddset(&blocked,SIGALRM);
    CHECK(!sigprocmask(SIG_BLOCK,&blocked,&old));
    CHECK(!alarm(5));
    pid_t child=fork();
    if(!child)_exit(alarm(0)!=0);
    CHECK(!status_of(child));
    struct itimerval previous,interval={{0,30000},{0,20000}};
    CHECK(!setitimer(ITIMER_REAL,&interval,&previous));
    CHECK(previous.it_value.tv_sec>=1 && previous.it_value.tv_sec<=5);
    CHECK(!getitimer(ITIMER_REAL,&previous) && previous.it_interval.tv_usec==30000);
    int sig;
    CHECK(!sigwait(&blocked,&sig) && sig==SIGALRM);
    CHECK(!sigwait(&blocked,&sig) && sig==SIGALRM);
    alarm(0);
    CHECK(!getitimer(ITIMER_REAL,&previous) && !previous.it_value.tv_sec && !previous.it_value.tv_usec);
    CHECK(!raise(SIGALRM) && !sigwait(&blocked,&sig) && sig==SIGALRM);
    CHECK(!sigprocmask(SIG_SETMASK,&old,NULL));
    received=0;
    CHECK(signal(SIGALRM,handler)!=SIG_ERR);
    interval.it_interval.tv_usec=0;
    CHECK(!setitimer(ITIMER_REAL,&interval,NULL));
    struct timespec remain,duration={2,0};
    CHECK(nanosleep(&duration,&remain)<0 && errno==EINTR && received==SIGALRM && remain.tv_sec>=1);
    interval.it_value.tv_usec=1000000;
    CHECK(setitimer(ITIMER_REAL,&interval,NULL)<0 && errno==EINVAL);
    CHECK(signal(SIGALRM,SIG_DFL)!=SIG_ERR);
    puts("timer and signal waits: PASS");
    return 0;
}

static int compare(const void *a,const void *b)
{
    int x=*(const int *)a,y=*(const int *)b;
    return (x>y)-(x<y);
}

static int runtime(void)
{
    struct termios term;
    if(isatty(0)) {
        CHECK(!tcgetattr(0,&term) && (term.c_lflag&ICANON) && (term.c_lflag&ECHO));
        CHECK(!tcdrain(0) && cfgetispeed(&term)==B38400 && cfgetospeed(&term)==B38400);
        struct termios timed=term;
        timed.c_lflag&=~(ICANON|ECHO);
        timed.c_cc[VMIN]=0;timed.c_cc[VTIME]=1;
        struct pollfd input={0,POLLIN,0};
        struct timespec before,after;
        char byte;
        CHECK(!clock_gettime(CLOCK_MONOTONIC,&before));
        CHECK(!tcsetattr(0,TCSANOW,&timed));
        int ready=poll(&input,1,0);
        int bytes=read(0,&byte,1);
        CHECK(!tcsetattr(0,TCSANOW,&term));
        CHECK(!clock_gettime(CLOCK_MONOTONIC,&after));
        CHECK(!ready && !bytes &&
              (after.tv_sec-before.tv_sec)*1000000000L+after.tv_nsec-before.tv_nsec>=100000000L);
        puts("terminal timed read: PASS");
    }
    struct utsname id;
    CHECK(!uname(&id) && !strcmp(id.sysname,"kilons") && !strcmp(id.machine,"amd64"));
    char name[128];
    CHECK(!gethostname(name,sizeof name) && !strcmp(name,id.nodename));
    CHECK(sysconf(_SC_PAGESIZE)==4096 && pathconf("/tmp",_PC_PIPE_BUF)==PIPE_BUF);
    CHECK(confstr(_CS_PATH,name,sizeof name)==5 && !strcmp(name,"/bin"));
    CHECK(snprintf(name,8,"%04d:%-5s",13,"K")==10 && !strcmp(name,"0013:K "));
    CHECK(snprintf(NULL,0,"%#x %d",15,-4)==6);
    char word[16],tag;
    int num,pos;
    unsigned hex;
    CHECK(sscanf("id:42 f0!","%15[a-z]:%d %x%n%c",word,&num,&hex,&pos,&tag)==4);
    CHECK(!strcmp(word,"id") && num==42 && hex==240 && pos==8 && tag=='!');
    CHECK(sscanf("","%d",&num)==EOF && sscanf("xx","%d",&num)==0);
    CHECK(sscanf("-010 0x25","%*i %i",&num)==1 && num==37);
    FILE *scratch=tmpfile();
    CHECK(scratch && tcgetattr(fileno(scratch),&term)<0 && errno==ENOTTY);
    CHECK(scratch && fprintf(scratch,"unit -1234 end")>0 && !fseek(scratch,0,SEEK_SET));
    CHECK(fscanf(scratch,"%15s%d",word,&num)==2 && !strcmp(word,"unit") && num==-1234);
    CHECK(fgetc(scratch)==' ' && fscanf(scratch,"%15s",word)==1 && !strcmp(word,"end"));
    CHECK(fscanf(scratch,"%d",&num)==EOF && feof(scratch) && !fclose(scratch));
    struct tm date;
    time_t when=-1;
    CHECK(gmtime_r(&when,&date) && strftime(name,sizeof name,"%F %T %z",&date));
    CHECK(!strcmp(name,"1969-12-31 23:59:59 +0000"));
    when=951782400;
    CHECK(gmtime_r(&when,&date) && strftime(name,sizeof name,"%F %a %j",&date));
    CHECK(!strcmp(name,"2000-02-29 Tue 060"));
    date.tm_mday++;
    CHECK(timegm(&date)==when+86400 && date.tm_mon==2 && date.tm_mday==1);
    when=1609459200;
    CHECK(gmtime_r(&when,&date) && strftime(name,sizeof name,"%G-%V-%u",&date));
    CHECK(!strcmp(name,"2020-53-5") && !strftime(name,4,"%Y",&date));
    when=2147483648L;
    CHECK(localtime_r(&when,&date) && mktime(&date)==when && date.tm_year==138);
    CHECK(isalpha('C') && !isdigit('C') && toupper('d')=='D');
    int array[]={7,1,9,4,6,4},key=6;
    qsort(array,6,sizeof(int),compare);
    CHECK(array[0]==1 && array[5]==9 && bsearch(&key,array,6,sizeof(int),compare)==array+3);
    char *end;
    CHECK(strtol("-0x20!",&end,0)==-32 && *end=='!');
    void *blocks[30]={0};
    for(unsigned round=0;round<40;round++) {
        for(unsigned i=0;i<30;i++) {
            blocks[i]=calloc(i+1,29);
            CHECK(blocks[i] && !((uintptr_t)blocks[i]%_Alignof(max_align_t)));
            CHECK(!((char *)blocks[i])[i]);
            ((char *)blocks[i])[i]=(char)i;
        }
        for(unsigned i=0;i<30;i+=2)free(blocks[i]);
        for(unsigned i=1;i<30;i+=2) {
            char *grown=realloc(blocks[i],2000);
            CHECK(grown && grown[i]==(char)i);
            free(grown);
        }
    }
    void *none=mmap(NULL,4096,PROT_NONE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    CHECK(none!=MAP_FAILED && write(1,none,1)==-1 && errno==EFAULT);
    CHECK(!mprotect(none,4096,PROT_READ|PROT_WRITE) && !*(char *)none && !munmap(none,4096));
    char file[]="/tmp/stream-XXXXXX";
    int fd=mkstemp(file);
    CHECK(fd>=0);
    FILE *stream=fdopen(fd,"w+");
    CHECK(stream && fprintf(stream,"%s %d\nline2\n","line",1)==13 && ftell(stream)==13);
    CHECK(!fseek(stream,0,SEEK_SET) && fgetc(stream)=='l' && ftell(stream)==1);
    CHECK(ungetc('l',stream)=='l');
    size_t size=0;
    char *line=NULL;
    CHECK(getline(&line,&size,stream)==7 && !strcmp(line,"line 1\n"));
    CHECK(getline(&line,&size,stream)==6 && !strcmp(line,"line2\n"));
    CHECK(getline(&line,&size,stream)==-1 && feof(stream) && !ferror(stream));
    free(line);
    CHECK(!fclose(stream));
    CHECK(!symlink(file,"/tmp/usercheck-link"));
    char *resolved=realpath("/tmp/./usercheck-link",NULL);
    CHECK(resolved && !strcmp(file,resolved));
    free(resolved);
    CHECK(!unlink("/tmp/usercheck-link") && !unlink(file));
    glob_t paths={.gl_offs=2};
    CHECK(!glob("/bin/c[al]*",GLOB_DOOFFS,NULL,&paths) && paths.gl_pathc>=2);
    CHECK(!paths.gl_pathv[0] && !paths.gl_pathv[1] && !strcmp(paths.gl_pathv[2],"/bin/cat"));
    globfree(&paths);
    CHECK(!fnmatch("[[:alpha:]]?[0-9]*","Ab8cd",0));
    return 0;
}

static int fifos(void)
{
    int dir=open("/tmp",O_DIRECTORY|O_RDONLY);
    CHECK(dir>=0);
    const char *name="/tmp/channel";
    mode_t mask=umask(0027);
    CHECK(!mkfifoat(dir,"channel",0666));
    umask(mask);
    CHECK(mkfifo(name,0600)<0 && errno==EEXIST);
    struct stat st;
    CHECK(!lstat(name,&st) && S_ISFIFO(st.st_mode) && (st.st_mode&0777)==0640);
    CHECK(!chmod(name,0600));
    CHECK(open(name,O_WRONLY|O_NONBLOCK)<0 && errno==ENXIO);
    int a=open(name,O_RDONLY|O_NONBLOCK);
    CHECK(a>=0 && !fchmod(a,0644));
    CHECK(!fstat(a,&st) && S_ISFIFO(st.st_mode) && (st.st_mode&0777)==0644);
    int second=open(name,O_RDONLY|O_NONBLOCK),copy=dup(a);
    CHECK(second>=0 && copy>=0 && !fcntl(copy,F_SETFL,0));
    CHECK(!(fcntl(a,F_GETFL)&O_NONBLOCK) && (fcntl(second,F_GETFL)&O_NONBLOCK));
    CHECK(!close(a) && !close(second));
    CHECK(!link(name,"/tmp/fifo-alias") && !rename(name,"/tmp/fifo-new"));
    int out=open("/tmp/fifo-alias",O_WRONLY|O_NONBLOCK|O_TRUNC);
    CHECK(out>=0 && !unlink("/tmp/fifo-alias") && !unlink("/tmp/fifo-new"));
    CHECK(!fstat(out,&st) && !st.st_nlink && S_ISFIFO(st.st_mode));
    CHECK(lseek(copy,0,SEEK_CUR)==-1 && errno==ESPIPE);
    CHECK(ftruncate(out,5)<0 && errno==EINVAL);
    CHECK(!mkfifo(name,0600) && open(name,O_WRONLY|O_NONBLOCK)<0 && errno==ENXIO);
    char bytes[16];
    struct iovec src[]={{"hi",2},{"!",1}};
    CHECK(writev(out,src,2)==3 && !close(out));
    struct pollfd p={copy,POLLIN,0};
    CHECK(poll(&p,1,0)==1 && p.revents==(POLLIN|POLLHUP));
    CHECK(read(copy,bytes,sizeof bytes)==3 && !memcmp(bytes,"hi!",3));
    CHECK(!read(copy,bytes,1) && !close(copy));
    /* Neither order of arrival may drop the initial handshake. */
    for(int reader=0;reader<2;reader++) {
        pid_t child=fork();
        if(!child) {
            int fd=openat(dir,"channel",reader?O_RDONLY:O_WRONLY);
            if(fd<0)_exit(1);
            if(reader)_exit(read(fd,bytes,2)!=2 || memcmp(bytes,"ok",2));
            _exit(write(fd,"ok",2)!=2);
        }
        CHECK(child>0);
        struct timespec delay={0,20000000};
        CHECK(!nanosleep(&delay,NULL));
        int fd=open(name,reader?O_WRONLY:O_RDONLY);
        CHECK(fd>=0);
        if(reader)CHECK(write(fd,"ok",2)==2);
        else CHECK(read(fd,bytes,2)==2 && !memcmp(bytes,"ok",2));
        CHECK(!close(fd) && !status_of(child));
    }
    struct sigaction action={.sa_handler=handler},previous;
    CHECK(!sigaction(SIGALRM,&action,&previous));
    received=0;
    struct itimerval timer={{0,0},{0,50000}};
    CHECK(!setitimer(ITIMER_REAL,&timer,NULL));
    CHECK(open(name,O_RDONLY)<0 && errno==EINTR && received==SIGALRM);
    CHECK(open(name,O_WRONLY|O_NONBLOCK)<0 && errno==ENXIO);
    CHECK(!sigaction(SIGALRM,&previous,NULL));
    CHECK(!unlink(name) && !close(dir));
    CHECK(system("cd /tmp && mkfifo -m 600 tunnel && [ -p tunnel ] || exit 10; "
                 "printf 'fifo-ok\\n' > tunnel & pid=$!; read value < tunnel; "
                 "wait $pid && rm tunnel && [ \"$value\" = fifo-ok ]")==0);
    puts("named FIFO rendezvous and cancellation: PASS");
    return 0;
}

static int communication(void)
{
    int fds[2];
    CHECK(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_CLOEXEC,0,fds));
    int a=fds[0],b=fds[1];
    char buf[128]={0};
    CHECK(fcntl(a,F_GETFD)==FD_CLOEXEC);
    CHECK(recv(a,buf,1,MSG_DONTWAIT)==-1 && errno==EAGAIN);
    struct stat info;
    CHECK(!fstat(a,&info) && S_ISSOCK(info.st_mode));
    int type=0;
    socklen_t len=sizeof type;
    CHECK(!getsockopt(a,SOL_SOCKET,SO_TYPE,&type,&len) && type==SOCK_STREAM && len==sizeof type);
    int copy=dup(b);
    CHECK(copy>=0 && !close(b));
    pid_t child=fork();
    if(!child) {
        close(a);
        if(recv(copy,buf,4,0)!=4 || memcmp(buf,"ping",4))_exit(1);
        if(read(copy,buf,1)!=0)_exit(2);
        if(write(copy,"pong",4)!=4)_exit(3);
        close(copy);
        _exit(0);
    }
    CHECK(child>0 && !close(copy));
    CHECK(send(a,"ping",4,0)==4 && !shutdown(a,SHUT_WR));
    CHECK(send(a,"?",1,MSG_NOSIGNAL)<0 && errno==EPIPE);
    struct pollfd test={a,POLLIN,0};
    CHECK(poll(&test,1,1000)==1 && (test.revents&POLLIN));
    CHECK(recv(a,buf,4,MSG_PEEK)==4 && !memcmp(buf,"pong",4));
    CHECK(read(a,buf,4)==4 && !memcmp(buf,"pong",4));
    CHECK(!status_of(child) && read(a,buf,1)==0);
    CHECK(!close(a));
    for(int i=0;i<20;i++) {
        CHECK(!socketpair(AF_UNIX,SOCK_STREAM|SOCK_NONBLOCK,0,fds));
        CHECK(fcntl(fds[0],F_GETFL)&O_NONBLOCK);
        CHECK(!close(fds[0]) && !close(fds[1]));
    }
    CHECK(!pipe(fds));
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attr;
    CHECK(!posix_spawnattr_init(&attr) && !posix_spawn_file_actions_init(&actions));
    CHECK(!posix_spawn_file_actions_addclose(&actions,fds[0]));
    CHECK(!posix_spawn_file_actions_adddup2(&actions,fds[1],1));
    CHECK(!posix_spawn_file_actions_addclose(&actions,fds[1]));
    CHECK(!posix_spawn_file_actions_addchdir(&actions,"/tmp"));
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask,SIGUSR1);
    CHECK(!posix_spawnattr_setsigmask(&attr,&mask));
    CHECK(!posix_spawnattr_setflags(&attr,POSIX_SPAWN_SETSIGMASK));
    char *args[]={"sh","-c","printf '%s:' \"$TEST\"; pwd",NULL};
    char *env[]={"TEST=child","PATH=/bin",NULL};
    CHECK(!posix_spawnp(&child,"sh",&actions,&attr,args,env));
    close(fds[1]);
    CHECK(!status_of(child));
    CHECK(read(fds[0],buf,sizeof buf)==11 && !memcmp(buf,"child:/tmp\n",11));
    close(fds[0]);
    CHECK(!posix_spawn_file_actions_destroy(&actions) && !posix_spawnattr_destroy(&attr));
    CHECK(posix_spawn(&child,"/missing",NULL,NULL,args,env)==ENOENT);
    CHECK(waitpid(-1,NULL,WNOHANG)==-1 && errno==ECHILD);
    FILE *input=popen("printf 'process pipe\\n'","r");
    CHECK(input && fgets(buf,sizeof buf,input) && !strcmp(buf,"process pipe\n") && !pclose(input));
    FILE *output=popen("cat >/tmp/usercheck-popen","w");
    CHECK(output && !fputs("pipe\n",output) && !pclose(output));
    CHECK(!stat("/tmp/usercheck-popen",&info) && info.st_size==5 && !unlink("/tmp/usercheck-popen"));
    int status=system("exit 17");
    CHECK(status>=0 && WIFEXITED(status) && WEXITSTATUS(status)==17);
    return 0;
}

static int mappings(void)
{
    const int rw=PROT_READ|PROT_WRITE;
    unsigned char *p=mmap(NULL,8192,rw,MAP_SHARED|MAP_ANONYMOUS,-1,0);
    CHECK(p!=MAP_FAILED);
    CHECK(mprotect(p,8192,PROT_READ|PROT_EXEC)==-1 && errno==EACCES);
    p[0]=23;
    pid_t child=fork();
    if(!child) {
        if(p[0]!=23 || mprotect(p,4096,PROT_READ))_exit(8);
        p[4096]=91;
        _exit(munmap(p,8192)!=0);
    }
    CHECK(!status_of(child) && p[4096]==91);
    char path[]="/tmp/mappingXXXXXX";
    int fd=mkstemp(path);
    CHECK(fd>=0 && write(fd,"image",5)==5);
    CHECK(mmap(p,8192,rw,MAP_PRIVATE|MAP_FIXED,fd,0)==MAP_FAILED && errno==ENXIO);
    CHECK(p[0]==23 && p[4096]==91 && lseek(fd,0,SEEK_CUR)==5);
    CHECK(mmap(p,4096,rw,MAP_PRIVATE|MAP_FIXED,fd,0)==p);
    CHECK(!memcmp(p,"image",5) && p[5]==0 && p[4095]==0 && p[4096]==91);
    p[0]='X';
    char byte;
    CHECK(lseek(fd,0,SEEK_CUR)==5 && pread(fd,&byte,1,0)==1 && byte=='i');
    CHECK(!close(fd) && !unlink(path) && p[0]=='X');
    CHECK(!munmap(p,8192));
    return 0;
}

static int utilities(void)
{
    char uid[32];
    snprintf(uid,sizeof uid,"%u",geteuid());
    CHECK(!setenv("CHECK_UID",uid,1));
    int status=system(
        "cd /tmp || exit 20; mkdir -p check/p && cd check || exit 21; "
        "printf 'z:3\\na:1\\na:1\\n' | tee raw | sort | uniq | cut -d : -f 1 > names; "
        "printf 'a\\nz\\n' > expect; cmp -s expect names || exit 22; "
        "cp names p && cmp -s p/names expect || exit 23; "
        "cp -f names names 2>/tmp/cp-log && exit 39; cmp -s names expect || exit 40; rm /tmp/cp-log; "
        "mkdir -p -m 700 private/ || exit 41; "
        "mv p/names saved && ln saved hard && ln -s saved soft || exit 24; "
        "test -L soft && cmp -s soft hard || exit 25; "
        "chmod 600 hard && touch hard && touch empty && test -f empty || exit 26; "
        "test \"$(wc -l < raw)\" = 3 || exit 27; "
        "test \"$(head -n 1 names)\" = a && test \"$(tail -n 1 names)\" = z || exit 28; "
        "test \"$(printf abc | cksum)\" = '1219131554 3' || exit 29; "
        "test \"$(basename /a/file.c .c)\" = file && test \"$(dirname /a/file.c)\" = /a || exit 30; "
        "test \"$(getconf PAGESIZE)\" = 4096 && test \"$(uname -s)\" = kilons || exit 31; "
        "test \"$(date -u +%Z)\" = UTC || exit 38; "
        "test \"$(env -i TEST=yes)\" = TEST=yes || exit 32; "
        "test \"$(printf 'hello' | base64 -w 0 | base64 -d)\" = hello || exit 42; "
        "test \"$(printf 'abC\\n' | tr a-z A-Z | grep -x ABC)\" = ABC || exit 43; "
        "test \"$(find . -maxdepth 1 -name saved -type f)\" = ./saved || exit 44; "
        "test \"$(printf 'one two\\n' | xargs echo)\" = 'one two' || exit 45; "
        "test \"$(seq -1 1 | wc -l)\" = 3 || exit 46; "
        "test \"$(id -u)\" = \"$CHECK_UID\" || exit 33; sleep 0 || exit 36; kill -0 $$ || exit 37; "
        "/bin/printf '%s\\n' done > printed && /bin/test -s printed || exit 34; "
        "/bin/false || /bin/true || exit 35; "
        "rm printed raw names expect saved hard soft empty && rmdir p && rmdir private && cd .. && rmdir check");
    if(status<0 || !WIFEXITED(status) || WEXITSTATUS(status)) {
        dprintf(2,"usercheck: utility script status %d\n",status<0?status:WEXITSTATUS(status));
        return 1;
    }
    puts("base utilities: PASS");
    return 0;
}

static int scripts(void)
{
    pid_t child=fork();
    if(!child) {
        execl("/bin/sh","sh","-c",
              "count=0; for x in \"$@\"; do count=$((count+1)); done; "
              "[ $count -eq 3 ] || exit 7; "
              "f() { case \"$1\" in a*) printf '%s\\n' yes ;; *) return 4 ;; esac; }; "
              "read left right <<END\nword $count\nEND\n"
              "[ \"$left:$right\" = word:3 ] || exit 11; "
              "v=$(f abc); [ \"$v\" = yes ] || exit 8; "
              "if false; then exit 9; else echo \"$v\" | cat > /tmp/sh-check; fi; "
              "read -r word < /tmp/sh-check; [ \"$word\" = yes ] || exit 10; "
              "while [ $count -gt 0 ]; do count=$((count-1)); done; "
              "false & job=$!; wait $job; [ $? -eq 1 ] && [ $count -eq 0 ]",
              "test","a b","","c",(char *)NULL);
        _exit(127);
    }
    CHECK(!status_of(child));
    CHECK(!unlink("/tmp/sh-check"));
    int result=system("trap 'echo $? > /tmp/on-exit' EXIT; "
                      "trap 'seen=yes; trap - USR1' USR1; kill -USR1 $$; "
                      "[ \"$seen\" = yes ] || exit 9; "
                      "IFS=: read a b <<'E'\nx\\:y:z:\nE\n"
                      "[ \"$a|$b\" = 'x:y|z' ] || exit 10; exit 7");
    CHECK(result>=0 && WIFEXITED(result) && WEXITSTATUS(result)==7);
    FILE *event=fopen("/tmp/on-exit","r");
    CHECK(event && fgetc(event)=='7' && fgetc(event)=='\n' && !fclose(event));
    CHECK(!unlink("/tmp/on-exit"));
    CHECK(system("command -v cp > /tmp/tool && read tool < /tmp/tool && rm /tmp/tool && "
                 "[ \"$tool\" = /bin/cp ] || exit 11; "
                 "set -- -abvalue -c arg; getopts ab:c: k && [ \"$k\" = a ] || exit 12; "
                 "getopts ab:c: k && [ \"$k:$OPTARG\" = b:value ] || exit 13; "
                 "getopts ab:c: k && [ \"$k:$OPTARG:$OPTIND\" = c:arg:4 ]")==0);
    CHECK(system("set -o pipefail; false | true && exit 8; set +o pipefail; "
                 "set -f; set -- /bin/c*; [ \"$1\" = '/bin/c*' ] || exit 9; "
                 "set -C; echo first > /tmp/protected || exit 10; "
                 "echo lost 2>/tmp/err > /tmp/protected && exit 11; "
                 "read x < /tmp/protected && [ \"$x\" = first ] || exit 12; "
                 "echo next >| /tmp/protected && rm /tmp/protected /tmp/err")==0);
    puts("shell signal and exit traps: PASS");
    return 0;
}

static sigjmp_buf escape;
static volatile sig_atomic_t fp_signal;
static void fp_handler(int sig)
{
    volatile double x=3.0;
    fp_signal=(sig==SIGUSR1 && sqrt(x*x)==3.0);
    (void)fesetround(FE_DOWNWARD);
}
static void jump_handler(int sig)
{
    if(sig==SIGUSR1)siglongjmp(escape,7);
}
static int floating_state(void)
{
    CHECK(FLT_RADIX==2 && LDBL_MANT_DIG==64);
    CHECK(!fesetround(FE_TONEAREST));
    CHECK(signal(SIGUSR1,fp_handler)!=SIG_ERR && !raise(SIGUSR1));
    CHECK(fp_signal && fegetround()==FE_TONEAREST);
    CHECK(signal(SIGUSR1,jump_handler)!=SIG_ERR);
    int value=sigsetjmp(escape,1);
    if(!value) {raise(SIGUSR1);CHECK(0);}
    CHECK(value==7 && fegetround()==FE_TONEAREST);
    CHECK(signal(SIGUSR1,SIG_DFL)!=SIG_ERR);
    long double wide=strtold("0x1.0000000000000002p0",NULL);
    CHECK(wide==1.0L+0x1p-63L && sqrtl(16.0L)==4.0L);
    char text[80];long double parsed=0;
    CHECK(snprintf(text,sizeof text,"%.21Lg",wide)>0);
    CHECK(sscanf(text,"%Lf",&parsed)==1 && parsed==wide);
    size_t bytes=1024*1024;
    unsigned char *p=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    CHECK(p!=MAP_FAILED);
    for(size_t i=0;i<bytes;i+=4096)p[i]=(unsigned char)(i/4096);
    CHECK(!mprotect(p+63*4096,3*4096,PROT_READ));
    CHECK(!mprotect(p+63*4096,3*4096,PROT_READ|PROT_WRITE));
    for(size_t i=0;i<bytes;i+=4096)CHECK(p[i]==(unsigned char)(i/4096));
    CHECK(!munmap(p,bytes));
    puts("floating state, signal jumps and large mappings: PASS");
    return 0;
}

static int private_fork(void)
{
    unsigned char *p=mmap(NULL,8192,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    CHECK(p!=MAP_FAILED);
    p[0]='A';p[4096]='B';
    int fd[2];
    CHECK(!pipe(fd));
    pid_t child=fork();
    if(child==0) {
        close(fd[0]);
        if(p[0]!='A' || mprotect(p+4096,4096,PROT_READ) ||
           mprotect(p+4096,4096,PROT_READ|PROT_WRITE))_exit(1);
        p[0]='C';p[4096]='D';
        _exit(write(fd[1],"Q",1)==1?0:2);
    }
    CHECK(child>0);
    close(fd[1]);
    /* read() writes into a private COW page through the kernel. */
    CHECK(read(fd[0],p+1,1)==1 && !status_of(child));
    CHECK(p[0]=='A' && p[1]=='Q' && p[4096]=='B');
    CHECK(!close(fd[0]) && !munmap(p,8192));
    puts("fork copy-on-write and kernel copyout: PASS");
    return 0;
}
static int cpu_usage(void)
{
    struct tms t;
    struct rusage r;
    CHECK(times(&t)!=(clock_t)-1 && clock()!=(clock_t)-1);
    CHECK(!getrusage(RUSAGE_SELF,&r) && r.ru_utime.tv_sec>=0);
    pid_t child=fork();
    if(!child) {
        volatile unsigned long n=0;
        for(unsigned long i=0;i<5000000;i++)n+=i;
        _exit(n?0:1);
    }
    CHECK(child>0 && !status_of(child));
    CHECK(!getrusage(RUSAGE_CHILDREN,&r));
    CHECK(times(&t)!=(clock_t)-1 && t.tms_cutime>=0 && t.tms_cstime>=0);
    CHECK(getrusage(999,&r)<0 && errno==EINVAL);
    puts("process CPU usage: PASS");
    return 0;
}

static int file_size_limit(void)
{
    struct rlimit saved,limited;
    struct sigaction action={0},previous;
    CHECK(!getrlimit(RLIMIT_FSIZE,&saved));
    char path[]="/tmp/limit-XXXXXX";
    int fd=mkstemp(path);
    CHECK(fd>=0 && !unlink(path));
    action.sa_handler=handler;
    sigemptyset(&action.sa_mask);
    CHECK(!sigaction(SIGXFSZ,&action,&previous));
    limited=saved;
    limited.rlim_cur=5;
    CHECK(!setrlimit(RLIMIT_FSIZE,&limited));
    received=0;
    CHECK(write(fd,"abc",3)==3 && write(fd,"defg",4)==2);
    CHECK(write(fd,"x",1)==-1 && errno==EFBIG && received==SIGXFSZ);
    received=0;
    CHECK(ftruncate(fd,6)==-1 && errno==EFBIG && received==SIGXFSZ);
    CHECK(!ftruncate(fd,2));
    CHECK(!setrlimit(RLIMIT_FSIZE,&saved));
    CHECK(!sigaction(SIGXFSZ,&previous,NULL) && !close(fd));
    puts("file size limit and SIGXFSZ: PASS");
    return 0;
}

static int filesystem_space(void)
{
    struct statvfs root,tmp,fdinfo;
    CHECK(!statvfs("/",&root) && !statvfs("/tmp",&tmp));
    CHECK(root.f_bsize==4096 && root.f_frsize==4096 && root.f_blocks>0);
    CHECK(root.f_bfree<=root.f_blocks && root.f_bavail<=root.f_bfree);
    CHECK(root.f_ffree<=root.f_files && (root.f_flag&ST_RDONLY));
    CHECK(tmp.f_blocks>0 && !(tmp.f_flag&ST_RDONLY));
    int fd=open("/tmp",O_RDONLY|O_DIRECTORY);
    CHECK(fd>=0 && !fstatvfs(fd,&fdinfo) && !close(fd));
    CHECK(fdinfo.f_fsid==tmp.f_fsid && fdinfo.f_blocks==tmp.f_blocks);
    CHECK(fstatvfs(-1,&fdinfo)<0 && errno==EBADF);
    CHECK(statvfs("/no-such-kilons-path",&fdinfo)<0 && errno==ENOENT);
    puts("statvfs and fstatvfs: PASS");
    return 0;
}

int main(void)
{
    if(private_fork() || cpu_usage() || file_size_limit() || filesystem_space() || floating_state() || vector_io() || masks() || timers() || fifos() || runtime() || communication() || mappings() || scripts() || utilities()){puts("usercheck: FAIL");return 1;}
    puts("usercheck: PASS");
    return 0;
}
