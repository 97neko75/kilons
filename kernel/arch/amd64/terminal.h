/* The console is shared across inherited and duplicated descriptors.
 * One completed line stays queued until all its bytes have been read. */
#include "../../../include/terminal.h"
#include "../../../include/signal_numbers.h"
static struct termios tty={
    .c_iflag=ICRNL,.c_lflag=ISIG|ICANON|ECHO|ECHOE|ECHOK,.c_cflag=CS8|CREAD,
    .c_ispeed=B38400,.c_ospeed=B38400,
    .c_cc={[VEOF]=4,[VERASE]=8,[VKILL]=21,[VMIN]=1,[VINTR]=3,[VQUIT]=28,
           [VSTART]=17,[VSTOP]=19,[VSUSP]=26}
};
static struct {
    unsigned char bytes[KILONS_MAX_CANON];
    unsigned pos,length;
    bool ready,interrupted;
    uint64_t sequence;
} tty_input;

static void terminal_reset(void) {
    tty_input.pos=tty_input.length=0;
    tty_input.ready=false;
    tty_input.interrupted=false;
    tty_input.sequence++;
}
static void terminal_flush(void) {
    terminal_reset();
    terminal_sequence="";
    while(keyboard_available())(void)keyboard_poll();
}
static void terminal_pump(uint64_t limit) {
    if(tty_input.ready)return;
    bool canonical=tty.c_lflag&ICANON;
    if(tty_input.pos){
        tty_input.length-=tty_input.pos;
        for(unsigned i=0;i<tty_input.length;i++)
            tty_input.bytes[i]=tty_input.bytes[i+tty_input.pos];
        tty_input.pos=0;
    }
    while(*terminal_sequence || keyboard_available()) {
        if(tty_input.length==sizeof tty_input.bytes || (!canonical && tty_input.length>=limit))break;
        unsigned char c=(unsigned char)terminal_byte();
        if(!c)break;
        if(tty.c_iflag&ISTRIP)c&=127;
        if(c=='\r') {
            if(tty.c_iflag&IGNCR)continue;
            if(tty.c_iflag&ICRNL)c='\n';
        } else if(c=='\n' && (tty.c_iflag&INLCR))c='\r';
        if((tty.c_lflag&ISIG) && c &&
           (c==tty.c_cc[VINTR] || c==tty.c_cc[VQUIT] || c==tty.c_cc[VSUSP])) {
            int sig=c==tty.c_cc[VINTR]?SIGINT:c==tty.c_cc[VQUIT]?SIGQUIT:SIGTSTP;
            if(tty.c_lflag&ECHO) {
                console_tty_putc('^');
                console_tty_putc(sig==SIGINT?'C':sig==SIGQUIT?'\\':'Z');
                console_tty_putc('\n');
            }
            if(!(tty.c_lflag&NOFLSH))terminal_flush();
            int foreground=posix_terminal_foreground();
            if(foreground>0)(void)ring3_terminal_signal((uint32_t)foreground,sig);
            tty_input.interrupted=true;
            continue;
        }
        if(canonical) {
            if(c && c==tty.c_cc[VEOF]) {tty_input.ready=true;break;}
            if(c && c==tty.c_cc[VERASE]) {
                if(tty_input.length>tty_input.pos) {
                    tty_input.length--;
                    if(tty.c_lflag&ECHO)console_tty_putc(tty.c_lflag&ECHOE?'\b':c);
                }
                continue;
            }
            if(c && c==tty.c_cc[VKILL]) {
                terminal_reset();
                if((tty.c_lflag&(ECHO|ECHOK))==(ECHO|ECHOK))console_tty_putc('\n');
                continue;
            }
            if(c=='\n' || (c && c==tty.c_cc[VEOL]))tty_input.ready=true;
            if(!tty_input.ready && tty_input.length+1>=sizeof tty_input.bytes)continue;
        }
        if((tty.c_lflag&ECHO) || (canonical && c=='\n' && (tty.c_lflag&ECHONL)))console_tty_putc(c);
        tty_input.bytes[tty_input.length++]=c;
        tty_input.sequence++;
        if(tty_input.ready)break;
    }
}

/* Polling does not start or advance a reader's deadline. */
static bool terminal_ready(void) {
    terminal_pump(tty.c_cc[VMIN]?tty.c_cc[VMIN]:1);
    if(tty.c_lflag&ICANON)return tty_input.ready;
    unsigned n=tty_input.length-tty_input.pos;
    return n && (tty.c_cc[VTIME] || n>=tty.c_cc[VMIN]);
}

/* VTIME is in deciseconds. With a nonzero VMIN the timeout starts on
 * the first byte and restarts for each subsequent byte. Only the reader
 * owns its timer, even when several processes inherit the same stdin. */
static bool terminal_wait(struct tty_deadline *timer,uint64_t count) {
    terminal_pump(count);
    if(tty_input.interrupted){timer->armed=false;return false;}
    unsigned n=tty_input.length-tty_input.pos;
    unsigned min=tty.c_cc[VMIN],time=tty.c_cc[VTIME];
    if(terminal_flags[0]&O_NONBLOCK){timer->armed=false;return false;}
    if(tty.c_lflag&ICANON){timer->armed=false;return !tty_input.ready;}
    if(min>count)min=(unsigned)count;
    if(min?n>=min:(n || !time))return false;
    if(!time || (min && !n)){timer->armed=false;return true;}
    uint64_t now=interrupt_ticks();
    if(!timer->armed || timer->sequence!=tty_input.sequence)
        *timer=(struct tty_deadline){now,tty_input.sequence,true};
    /* 100 Hz PIT, round the first partial tick up. */
    return now-timer->start<=(uint64_t)time*10;
}

static int terminal_begin(struct tty_deadline *timer,uint64_t count) {
    if(terminal_wait(timer,count))return -EAGAIN;
    timer->armed=false;
    if(tty_input.interrupted){tty_input.interrupted=false;return -EINTR;}
    unsigned n=tty_input.length-tty_input.pos;
    if((tty.c_lflag&ICANON)?!tty_input.ready:(!n && (terminal_flags[0]&O_NONBLOCK)))
        return -EAGAIN;
    if(!n)terminal_reset(); /* consume a canonical EOF exactly once */
    return n>count?(int)count:(int)n;
}

static void terminal_copy(char *dst,unsigned n) {
    for(unsigned i=0;i<n;i++)dst[i]=(char)tty_input.bytes[tty_input.pos++];
    if(tty_input.pos==tty_input.length)terminal_reset();
}

static void terminal_console_size(unsigned short size[4]) {
#ifdef KILONS_HOST_TEST
    size[0]=KILONS_CONSOLE_ROWS;size[1]=KILONS_CONSOLE_COLS;
    size[2]=size[3]=0;
#else
    console_get_winsize(size);
#endif
}
static long terminal_control(int backend,uint64_t op,uint64_t address) {
    if(backend<-3 || backend>-1)return -25;
    if(op==KILONS_TTYNAME) {
        const char name[KILONS_TTYNAME_MAX]="/dev/console";
        if(!vm_user_check(address,sizeof name,1))return -EFAULT;
        store_user(address,name,sizeof name);
        return 0;
    }
    if(op==KILONS_TIOCGWINSZ) {
        unsigned short size[4];
        terminal_console_size(size);
        if(!vm_user_check(address,sizeof size,1))return -EFAULT;
        store_user(address,size,sizeof size);
        return 0;
    }
    if(op==KILONS_TIOCSWINSZ) {
        unsigned short size[4];
        if(!vm_user_check(address,sizeof size,0))return -EFAULT;
        const unsigned char *src=(const unsigned char *)(uintptr_t)address;
        for(size_t i=0;i<sizeof size;i++)((unsigned char *)size)[i]=src[i];
        /* The boot console has fixed geometry. PTYs can be resized separately. */
        unsigned short current[4];terminal_console_size(current);
        return size[0]==current[0] && size[1]==current[1] &&
               (!size[2] || size[2]==current[2]) && (!size[3] || size[3]==current[3])?0:-K_ENOTSUP;
    }
    if(op==KILONS_TCGETPGRP)return posix_terminal_getpgrp(backend);
    if(op==KILONS_TCSETPGRP)
        return address>UINT32_MAX?-EINVAL:posix_terminal_setpgrp(backend,(uint32_t)address);
    if(op==KILONS_TCGETSID)return posix_terminal_getsid(backend);
    if(op==KILONS_TCDRAIN)return 0; /* console writes are synchronous */
    if(op>=KILONS_TCFLUSH && op<=KILONS_TCFLUSH+TCIOFLUSH) {
        if(op!=KILONS_TCFLUSH+TCOFLUSH)terminal_flush();
        return 0;
    }
    if(op>KILONS_TCSET+TCSAFLUSH)return -EINVAL;
    if(!vm_user_check(address,sizeof tty,op==KILONS_TCGET))return -EFAULT;
    unsigned char *bytes=(unsigned char *)(uintptr_t)address;
    if(op==KILONS_TCGET) {
        for(size_t i=0;i<sizeof tty;i++)bytes[i]=((unsigned char *)&tty)[i];
        return 0;
    }
    struct termios next;
    for(size_t i=0;i<sizeof tty;i++)((unsigned char *)&next)[i]=bytes[i];
    if((next.c_iflag&~(IGNCR|ICRNL|INLCR|ISTRIP)) || next.c_oflag ||
       next.c_cflag!=(CS8|CREAD) || next.c_ispeed!=B38400 || next.c_ospeed!=B38400 ||
       (next.c_lflag&~(ISIG|ICANON|ECHO|ECHOE|ECHOK|ECHONL|NOFLSH|TOSTOP)))return -K_ENOTSUP;
    if(op==KILONS_TCSET+TCSAFLUSH)terminal_flush();
    else if(!(next.c_lflag&ICANON))tty_input.ready=false;
    tty_input.sequence++;
    tty=next;
    return 0;
}
