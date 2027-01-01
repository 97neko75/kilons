/* musl's internal syscall vocabulary is translated to the native kilons ABI.
 * The only machine entry is int 0x80. Unsupported operations return ENOSYS. */
#include "native.h"
#include <errno.h>
#include <signal.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include "bits/statvfs_abi.h"
#include <sys/wait.h>
#include <sys/resource.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <poll.h>
#include <time.h>
#include <string.h>

struct native_action { unsigned long handler,mask; int flags; unsigned reserved; };
struct musl_action { void (*handler)(int); unsigned long flags; void (*restorer)(void); unsigned mask[2]; };
static unsigned long mask_to_native(unsigned long v) { return (v<<1)&0xbffefffeUL; }
static unsigned long mask_from_native(unsigned long v) { return v>>1; }
static int flags_to_native(unsigned long f)
{
    return ((f&SA_RESTART)?1:0)|((f&SA_NODEFER)?2:0)|((f&SA_RESETHAND)?4:0)|
           ((f&SA_NOCLDSTOP)?8:0)|((f&SA_NOCLDWAIT)?16:0)|((f&SA_SIGINFO)?32:0);
}
static int flags_from_native(int f)
{
    return ((f&1)?SA_RESTART:0)|((f&2)?SA_NODEFER:0)|((f&4)?SA_RESETHAND:0)|
           ((f&8)?SA_NOCLDSTOP:0)|((f&16)?SA_NOCLDWAIT:0)|((f&32)?SA_SIGINFO:0);
}

/* Native ppoll uses its fifth argument to distinguish select semantics.
 * musl's public syscall vocabulary instead passes the signal-set size there. */
static long native_poll(struct pollfd *fds, unsigned long count,
                        const struct timespec *timeout, const sigset_t *mask,
                        int selecting)
{
    unsigned long native_mask=mask?mask_to_native(*(const unsigned long *)mask):0;
    return kilons_raw(271,(long)fds,count,(long)timeout,mask?(long)&native_mask:0,selecting,0);
}

static long native_select(long count, fd_set *readset, fd_set *writeset,
                          fd_set *exceptset, const struct timespec *timeout,
                          const sigset_t *mask)
{
    if(count<0 || count>FD_SETSIZE)return -EINVAL;
    struct pollfd fds[FD_SETSIZE];
    unsigned used=0;
    for(int fd=0;fd<count;fd++) {
        short events=0;
        if(readset && FD_ISSET(fd,readset))events|=POLLIN;
        if(writeset && FD_ISSET(fd,writeset))events|=POLLOUT;
        if(exceptset && FD_ISSET(fd,exceptset))events|=POLLPRI;
        if(events)fds[used++]=(struct pollfd){fd,events,0};
    }
    long result=native_poll(fds,used,timeout,mask,1);
    if(result<0)return result;
    for(unsigned i=0;i<used;i++)if(fds[i].revents&POLLNVAL)return -EBADF;
    if(readset)FD_ZERO(readset);
    if(writeset)FD_ZERO(writeset);
    if(exceptset)FD_ZERO(exceptset);
    int ready=0;
    for(unsigned i=0;i<used;i++) {
        int fd=fds[i].fd;
        short events=fds[i].events, revents=fds[i].revents;
        if(readset && (events&POLLIN) && (revents&(POLLIN|POLLHUP|POLLERR))) {
            FD_SET(fd,readset);ready++;
        }
        if(writeset && (events&POLLOUT) && (revents&(POLLOUT|POLLERR))) {
            FD_SET(fd,writeset);ready++;
        }
        if(exceptset && (events&POLLPRI) && (revents&POLLPRI)) {
            FD_SET(fd,exceptset);ready++;
        }
    }
    return ready;
}

static long native_select_timeval(long count,fd_set *r,fd_set *w,fd_set *e,
                                  struct timeval *tv)
{
    struct timespec timeout={0},start={0},end={0};
    if(tv) {
        if(tv->tv_sec<0 || tv->tv_usec<0 || tv->tv_usec>=1000000)return -EINVAL;
        timeout=(struct timespec){tv->tv_sec,tv->tv_usec*1000};
        (void)kilons_raw(228,CLOCK_MONOTONIC,(long)&start,0,0,0,0);
    }
    long result=native_select(count,r,w,e,tv?&timeout:0,0);
    if(tv && (result>=0 || result==-EINTR)) {
        (void)kilons_raw(228,CLOCK_MONOTONIC,(long)&end,0,0,0,0);
        long sec=timeout.tv_sec-(end.tv_sec-start.tv_sec);
        long nsec=timeout.tv_nsec-(end.tv_nsec-start.tv_nsec);
        if(nsec<0){sec--;nsec+=1000000000;}
        if(sec<0){sec=0;nsec=0;}
        tv->tv_sec=sec;tv->tv_usec=nsec/1000;
    }
    return result;
}
long __kilons_syscall(long n,long a,long b,long c,long d,long e,long f)
{
    if(n==290 || n==284)return kilons_raw(640,a,n==290?b:0,0,0,0,0);
    if(n==7) {
        struct timespec timeout={c>=0?c/1000:0,c>=0?(c%1000)*1000000:0};
        return native_poll((void *)a,b,c>=0?&timeout:0,0,0);
    }
    if(n==271)return native_poll((void *)a,b,(void *)c,(void *)d,0);
    if(n==23)return native_select_timeval(a,(void *)b,(void *)c,(void *)d,(void *)e);
    if(n==133 || n==259) {
        long dir=n==133?-100:a,path=n==133?a:b,mode=n==133?b:c;
        if((mode&S_IFMT)!=S_IFIFO)return -ENOTSUP;
        return kilons_raw(259,dir,path,mode&07777,0,0,0);
    }
    if(n==270) {
        struct {const sigset_t *mask; unsigned long size;} *data=(void *)f;
        if(data && data->mask && data->size!=8)return -EINVAL;
        return native_select(a,(void *)b,(void *)c,(void *)d,(void *)e,data?data->mask:0);
    }
    if(n==13) {
        struct musl_action *in=(void *)b,*out=(void *)c;
        struct native_action na={0},old={0};
        if(in) {
            na.handler=(unsigned long)in->handler;
            na.mask=mask_to_native(*(unsigned long *)in->mask);
            na.flags=flags_to_native(in->flags);
        }
        extern void __restore_rt(void);
        long r=kilons_raw(13,a,in?(long)&na:0,out?(long)&old:0,(long)__restore_rt,0,0);
        if(!r && out) {
            memset(out,0,sizeof *out);out->handler=(void *)old.handler;
            out->flags=flags_from_native(old.flags);out->restorer=__restore_rt;
            *(unsigned long *)out->mask=mask_from_native(old.mask);
        }
        return r;
    }
    if(n==14) {
        unsigned long in=b?mask_to_native(*(unsigned long *)b):0,out=0;
        long r=kilons_raw(14,a,b?(long)&in:0,c?(long)&out:0,0,0,0);
        if(!r && c)*(unsigned long *)c=mask_from_native(out);
        return r;
    }
    if(n==127) {
        unsigned long out=0;
        long r=kilons_raw(127,(long)&out,0,0,0,0,0);
        if(!r && a)*(unsigned long *)a=mask_from_native(out);
        return a?r:-EFAULT;
    }
    if(n==130 || n==128) {
        if(!a)return -EFAULT;
        unsigned long mask=mask_to_native(*(unsigned long *)a);
        if(n==130)return kilons_raw(130,(long)&mask,0,0,0,0,0);
        /* sigtimedwait uses a native 40-byte siginfo, converted to musl. */
        struct native_info { int signo,code,err,pid; unsigned uid; int status; union sigval value; int timer,overrun; } ni={0};
        long r=kilons_raw(618,(long)&mask,b?(long)&ni:0,c,0,0,0);
        if(r>0 && b) {
            siginfo_t *si=(void *)b;memset(si,0,sizeof *si);
            si->si_signo=ni.signo;si->si_code=ni.code;si->si_errno=ni.err;
            si->si_pid=ni.pid;si->si_uid=ni.uid;
            if(ni.signo==SIGCHLD)si->si_status=ni.status;
            else si->si_value=ni.value;
        }
        return r;
    }
    if(n==129) {
        siginfo_t *si=(void *)c;
        if(!si)return -EFAULT;
        return kilons_raw(617,a,b,si->si_value.sival_ptr?(long)si->si_value.sival_ptr:0,0,0,0);
    }
    if(n==202) {
        int op=(int)b, shared=!(op&128);op&=~128;
        if(op==0)return d?kilons_raw(609,a,c,d,shared,0,0):kilons_raw(606,a,c,0,shared,0,0);
        if(op==1)return kilons_raw(607,a,c,0,shared,0,0);
        return -ENOSYS;
    }
    if(n==309) {
        long cpu=kilons_raw(634,0,0,0,0,0,0);
        if(cpu<0)return cpu;
        if(a)*(unsigned *)a=(unsigned)cpu;
        if(b)*(unsigned *)b=0;
        return 0;
    }
    if(n==318) { long r=kilons_raw(614,a,b,0,0,0,0);return r<0?r:b; }
    if(n==218)return kilons_raw(631,a,0,0,0,0,0);
    if(n==186)return kilons_raw(604,0,0,0,0,0,0);
    if(n==200)return kilons_raw(605,a,b,0,0,0,0);
    if(n==234)return kilons_raw(605,b,c,0,0,0,0);
    if(n==231)return kilons_raw(231,a,0,0,0,0,0);
    if(n==60)return kilons_raw(601,a,0,0,0,0,0);
    if(n==615 || n==616 || n==632)return kilons_raw(n,a,b,c,d,e,f);
    if(n==273)return kilons_raw(632,a,b,0,0,0,0);
    if(n==274)return 0; /* Robust mutexes are supported by the native kernel. */
    if(n==72) {
        /* O_LARGEFILE is a no-op on this 64-bit target. */
        if(b==4)c&=~0100000UL;
        return kilons_raw(n,a,b,c,d,e,f);
    }
    if(n==2 || n==257) {
        long *flags=n==2?&b:&c;
        *flags &= ~0100000UL;
        return kilons_raw(n,a,b,c,d,e,f);
    }
    if(n==247) {
        /* Native wait returns the PID and a packed status; musl expects
         * waitid to return zero and populate a siginfo_t. */
        if(!c)return -EFAULT;
        if((a!=P_ALL && a!=P_PID && a!=P_PGID) ||
           (a==P_PID && !b) || !(d&(WEXITED|WSTOPPED|WCONTINUED)) ||
           (d&~(WEXITED|WSTOPPED|WCONTINUED|WNOHANG|WNOWAIT)))return -EINVAL;
        unsigned event[2]={0};
        int selector=a==P_ALL?-1:a==P_PID?(int)b:0;
        long r=kilons_raw(247,selector,(long)event,
            (d&WNOHANG)|((d&WNOWAIT)?2:0)|(d&WEXITED)|
            ((d&WSTOPPED)?8:0)|((d&WCONTINUED)?16:0),a==P_PGID?b:0,0,0);
        if(r<0)return r;
        siginfo_t *si=(void *)c;memset(si,0,sizeof *si);
        if(r) {
            int status=(int)event[0];si->si_pid=r;si->si_uid=event[1];si->si_signo=SIGCHLD;
            if(WIFEXITED(status)){si->si_code=CLD_EXITED;si->si_status=WEXITSTATUS(status);}
            else if(WIFSTOPPED(status)){si->si_code=CLD_STOPPED;si->si_status=WSTOPSIG(status);}
            else if(WIFCONTINUED(status)){si->si_code=CLD_CONTINUED;si->si_status=SIGCONT;}
            else {si->si_code=CLD_KILLED;si->si_status=WTERMSIG(status);}
        }
        return 0;
    }
    if(n==61 && (c & (WUNTRACED|WCONTINUED))) {
        if(c & ~(WNOHANG|WUNTRACED|WCONTINUED))return -EINVAL;
        unsigned event[2]={0};
        long r=kilons_raw(247,a,(long)event,WEXITED|(c&WNOHANG)|
            ((c&WUNTRACED)?8:0)|((c&WCONTINUED)?16:0),0,0,0);
        if(r>0 && b)*(int *)b=(int)event[0];
        return r;
    }
    if(n==137 || n==138) {
        if(!b)return -EFAULT;
        struct kilons_statvfs v={0};
        long r=kilons_raw(n,a,(long)&v,0,0,0,0);
        if(r<0)return r;
        struct statfs *s=(void *)b;
        *s=(struct statfs){.f_type=0x4b4653,.f_bsize=v.bsize,.f_blocks=v.blocks,
            .f_bfree=v.bfree,.f_bavail=v.bavail,.f_files=v.files,.f_ffree=v.ffree,
            .f_fsid={{(int)v.fsid,0}},.f_namelen=v.namemax,.f_frsize=v.frsize,.f_flags=v.flag};
        return 0;
    }
    if(n==262) { /* native stat carries an explicit structure size */
        struct kilons_native_stat st;
        if(!c)return -EFAULT;
        long r=(d==0x1000 && b && !*(const char *)b)
            ?kilons_raw(5,a,(long)&st,sizeof st,0,0,0)
            :kilons_raw(262,a,b,(long)&st,d,sizeof st,0);
        if(r)return r;
        struct stat *dst=(void *)c;
        *dst=(struct stat){.st_mode=st.mode,.st_size=st.size,.st_ino=st.ino,
            .st_uid=st.uid,.st_gid=st.gid,.st_dev=st.dev,.st_nlink=st.nlink,
            .st_rdev=st.rdev,.st_blksize=st.blksize,.st_blocks=st.blocks,
            .st_atim={st.atim.sec,st.atim.nsec},.st_mtim={st.mtim.sec,st.mtim.nsec},
            .st_ctim={st.ctim.sec,st.ctim.nsec}};
        return 0;
    }
    if(n==5 || n==4 || n==6) {
        struct kilons_native_stat st;
        long r=n==6?kilons_raw(262,-100,a,(long)&st,0x100,sizeof st,0)
                   :kilons_raw(n,a,(long)&st,sizeof st,0,0,0);
        if(r)return r;
        if(!b)return -EFAULT;
        *(struct stat *)b=(struct stat){.st_mode=st.mode,.st_size=st.size,.st_ino=st.ino,
            .st_uid=st.uid,.st_gid=st.gid,.st_dev=st.dev,.st_nlink=st.nlink,
            .st_rdev=st.rdev,.st_blksize=st.blksize,.st_blocks=st.blocks,
            .st_atim={st.atim.sec,st.atim.nsec},.st_mtim={st.mtim.sec,st.mtim.nsec},
            .st_ctim={st.ctim.sec,st.ctim.nsec}};
        return 0;
    }
    if(n==217) { /* musl readdir consumes variable length records */
        extern long __kilons_getdents(long,void *,size_t);
        return __kilons_getdents(a,(void *)b,c);
    }
    /* musl uses the legacy chown numbers on x86-64. The native kernel
     * represents all ownership changes through fchownat, including fds. */
    if(n==92 || n==94)return kilons_raw(260,-100,a,b,c,n==94?0x100:0,0);
    if(n==93)return kilons_raw(260,a,0,b,c,0,1);
    /* musl futimens uses utimensat(fd, NULL, ...); kilons has a by-fd flag. */
    if(n==280)return kilons_raw(280,a,b,c,d,!b,0);
    if(n==86)return kilons_raw(265,-100,a,-100,b,0,0);
    if(n==117 || n==118 || n==119 || n==120)
        return kilons_raw(n==117?612:n==118?610:n==119?613:611,a,b,c,0,0,0);
    /* Native descriptor exec takes (fd, argv, envp). */
    if(n==322) {
        if(!b || *(const char *)b || d==0 || e!=0x1000)return -ENOSYS;
        return kilons_raw(322,a,c,d,0,0,0);
    }
    if(n==268)return kilons_raw(452,a,b,c,d,0,0);
    if(n==269)return kilons_raw(439,a,b,c,d,0,0);
    if(n==54)return -ENOPROTOOPT;
    /* Native entries with the same argument layouts. */
    switch(n) {
    case 0: case 1: case 3: case 16: case 8: case 9: case 10: case 11:
    case 17: case 18: case 19: case 20: case 21: case 22: case 24: case 26: case 27: case 28:
    case 32: case 33: case 34: case 35: case 36: case 38: case 39:
    case 41: case 42: case 43: case 44: case 45: case 46: case 47:
    case 48: case 49: case 50: case 51: case 52: case 53: case 55:
    case 57: case 58: case 59: case 61: case 62: case 63: case 74:
    case 76: case 77: case 79: case 80: case 81: case 82: case 83:
    case 84: case 87: case 88: case 89: case 90: case 91: case 95:
    case 102: case 104: case 105: case 106: case 107: case 108:
    case 109: case 110: case 112: case 115: case 117: case 119:
    case 121: case 124: case 137: case 138: case 140: case 141: case 158: case 162:
    case 228: case 229: case 230: case 247: case 257: case 258:
    case 260: case 263: case 264: case 265: case 266: case 267:
    case 280: case 288: case 292: case 293: case 295:
    case 296: case 322: case 439: case 452: case 512:
        return kilons_raw(n,a,b,c,d,e,f);
    default:return -ENOSYS;
    }
}
