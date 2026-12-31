#include <kilons/user_signal.h>
#include "../../include/ucontext_abi.h"
static uint64_t bit(int sig) { return 1ULL<<sig; }
static bool valid_restorer(const struct vm_space *vm,uint64_t address) {
    /* libc's private restorer is deliberately a seven-byte ABI sequence:
     * mov $15,%eax; int $0x80.  Checking the bytes prevents a process from
     * registering an arbitrary executable address and later manufacturing a
     * signal-return frame by jumping to address+7. */
    static const uint8_t expected[KILONS_SIGNAL_RESTORER_BYTES]={
        0xb8,0x0f,0x00,0x00,0x00,0xcd,0x80
    };
    uint8_t actual[KILONS_SIGNAL_RESTORER_BYTES];
    if(!address || !vm_space_copyin(vm,actual,address,sizeof actual))return false;
    for(unsigned i=0;i<sizeof actual;i++)if(actual[i]!=expected[i])return false;
    return true;
}
static uint64_t blockable(uint64_t mask) {
    return mask & KILONS_SIGNAL_SET & ~(bit(SIGSTOP)|bit(SIGKILL));
}
bool signal_valid(int sig) {
    return sig>0 && sig<32 && (bit(sig)&KILONS_SIGNAL_SET);
}
bool signal_stop(int sig) {
    return sig==SIGSTOP || sig==SIGTSTP || sig==SIGTTIN || sig==SIGTTOU;
}
bool signal_ignored(const struct user_signals *s,int sig) {
    uint64_t handler=s->actions[sig].handler;
    return handler==1 || (!handler && (sig==SIGCONT || sig==SIGCHLD || sig==SIGURG || sig==SIGWINCH));
}
void signal_discard(struct user_signals *s,int sig) {
    s->pending&=~bit(sig);
    unsigned out=0;
    for(unsigned i=0;i<s->queued;i++)if(s->events[i].si_signo!=sig)s->events[out++]=s->events[i];
    s->queued=out;
}
int signal_queue_info(struct user_signals *s,int sig,const struct kilons_siginfo *info,bool queued) {
    if(!signal_valid(sig))return -22;
    if(signal_stop(sig))signal_discard(s,SIGCONT);
    if(sig==SIGCONT) {
        signal_discard(s,SIGSTOP);signal_discard(s,SIGTSTP);
        signal_discard(s,SIGTTIN);signal_discard(s,SIGTTOU);
    }
    if(sig==SIGSTOP || signal_ignored(s,sig))return 0;
    if(!queued && (s->pending&bit(sig)))return 0;
    if(s->queued==32)return -11;
    struct kilons_siginfo value={.si_signo=sig,.si_code=KILONS_SI_USER};
    if(info)value=*info;
    value.si_signo=sig;
    s->events[s->queued++]=value;s->pending|=bit(sig);return 0;
}
void signal_queue(struct user_signals *s,int sig) {
    if(signal_queue_info(s,sig,0,false)==-11)s->pending|=bit(sig);
}
bool signal_take(struct user_signals *s,int sig,struct kilons_siginfo *info) {
    if(!(s->pending&bit(sig)))return false;
    struct kilons_siginfo value={.si_signo=sig,.si_code=KILONS_SI_USER};
    for(unsigned i=0;i<s->queued;i++)if(s->events[i].si_signo==sig) {
        value=s->events[i];
        for(unsigned j=i+1;j<s->queued;j++)s->events[j-1]=s->events[j];
        s->queued--;break;
    }
    s->pending&=~bit(sig);
    for(unsigned i=0;i<s->queued;i++)if(s->events[i].si_signo==sig)s->pending|=bit(sig);
    if(info)*info=value;
    return true;
}
int signal_ready(const struct user_signals *s) {
    uint64_t ready=s->pending & ~s->mask;
    if(ready & bit(SIGKILL))return SIGKILL;
    for(int sig=1;sig<32;sig++)if(ready & bit(sig))return sig;
    return 0;
}
void signal_after_exec(struct user_signals *s) {
    s->depth=0;
    s->suspended=false;
    for(int sig=1;sig<32;sig++) {
        if(s->actions[sig].handler!=1)s->actions[sig]=(struct user_action){0};
        s->restorers[sig]=0;
        if(signal_ignored(s,sig))signal_discard(s,sig);
    }
}
long signal_action(struct user_signals *s,const struct vm_space *vm,const struct user_context *r) {
    int sig=(int)r->rdi;
    if(!signal_valid(sig) || (r->rsi && (sig==SIGKILL || sig==SIGSTOP)))return -22;
    struct user_action action;
    if(r->rsi) {
        if(!vm_space_copyin(vm,&action,r->rsi,sizeof action))return -14;
        if(action.flags & ~(SA_RESTART|SA_NODEFER|SA_RESETHAND|SA_NOCLDSTOP|SA_NOCLDWAIT|KILONS_SA_SIGINFO) ||
           action.reserved)return -22;
        if(action.handler>1 && (!vm_space_check_execute(vm,action.handler,1) ||
                                !vm_space_check_execute(vm,r->r10,KILONS_SIGNAL_RESTORER_BYTES) ||
                                !valid_restorer(vm,r->r10)))return -14;
        action.mask=blockable(action.mask);
        action.reserved=0;
    }
    if(r->rdx && !vm_space_copyout(vm,r->rdx,&s->actions[sig],sizeof action))return -14;
    if(r->rsi) {
        s->actions[sig]=action;
        s->restorers[sig]=r->r10;
        if(signal_ignored(s,sig))signal_discard(s,sig);
    }
    return 0;
}
long signal_mask(struct user_signals *s,const struct vm_space *vm,const struct user_context *r) {
    uint64_t next=s->mask,set;
    if(r->rsi) {
        if(!vm_space_copyin(vm,&set,r->rsi,sizeof set))return -14;
        switch(r->rdi) {
        case SIG_BLOCK: next|=set; break;
        case SIG_UNBLOCK: next&=~set; break;
        case SIG_SETMASK: next=set; break;
        default: return -22;
        }
    }
    if(r->rdx && !vm_space_copyout(vm,r->rdx,&s->mask,sizeof s->mask))return -14;
    s->mask=blockable(next);
    return 0;
}
long signal_suspend(struct user_signals *s,const struct vm_space *vm,uint64_t address) {
    uint64_t mask;
    if(!vm_space_copyin(vm,&mask,address,sizeof mask))return -14;
    s->suspend_mask=s->mask;
    s->suspended=true;
    s->mask=blockable(mask);
    return 0;
}
void signal_cancel_suspend(struct user_signals *s) {
    if(!s->suspended)return;
    s->mask=s->suspend_mask;
    s->suspended=false;
}
bool signal_enter(struct user_signals *s,const struct vm_space *vm,struct user_context *r,int sig) {
    if(!s||!vm||!r||!signal_valid(sig)||r->rsp<136U)return false;
    struct user_action action=s->actions[sig];

    if((action.flags&KILONS_SA_SIGINFO) &&
       r->rsp<128U+128U+sizeof(kilons_ucontext_t)+38U)
        return false;
    uint64_t info_sp=((r->rsp-128-128)&~15ULL);
    uint64_t sp=(action.flags&KILONS_SA_SIGINFO)?info_sp-8:((r->rsp-128)&~15ULL)-8;
    uint64_t context_sp=0;
    if(action.flags&KILONS_SA_SIGINFO) {
        context_sp=(info_sp-sizeof(kilons_ucontext_t))&~15ULL;
        sp=context_sp-8;
        kilons_ucontext_t context={0};
        context.uc_stack.ss_flags=2; /* No alternate signal stack installed. */
        context.uc_sigmask[0]=(s->suspended?s->suspend_mask:s->mask)>>1;
        uint64_t *g=context.uc_mcontext.gregs;
        g[0]=r->r8;g[1]=r->r9;g[2]=r->r10;g[3]=r->r11;
        g[4]=r->r12;g[5]=r->r13;g[6]=r->r14;g[7]=r->r15;
        g[8]=r->rdi;g[9]=r->rsi;g[10]=r->rbp;g[11]=r->rbx;
        g[12]=r->rdx;g[13]=r->rax;g[14]=r->rcx;g[15]=r->rsp;
        g[16]=r->rip;g[17]=r->flags;g[18]=r->cs;
        g[21]=context.uc_sigmask[0];
        unsigned char info[128]={0};
        int *words=(int *)(void *)info;
        words[0]=s->delivery.si_signo;words[1]=s->delivery.si_errno;
        words[2]=s->delivery.si_code;words[4]=s->delivery.si_pid;
        words[5]=s->delivery.si_uid;
        if(sig==SIGCHLD)words[6]=s->delivery.si_status;
        else *(uint64_t *)(void *)(info+24)=(uint64_t)(uintptr_t)s->delivery.si_value.sival_ptr;
        if(!vm_space_copyout(vm,info_sp,info,sizeof info) ||
           !vm_space_copyout(vm,context_sp,&context,sizeof context))return false;
    }
    if(s->depth==32 || (action.handler>1 &&
        !valid_restorer(vm,s->restorers[sig])) ||
        !vm_space_copyout(vm,sp,&s->restorers[sig],sizeof(uint64_t)))return false;
    struct saved_handler *frame=&s->frames[s->depth++];
    frame->context=*r;
    frame->mask=s->suspended?s->suspend_mask:s->mask;
    frame->restorer=s->restorers[sig];
    frame->context_sp=context_sp;
    s->suspended=false;
    s->mask|=action.mask;
    if(!(action.flags&SA_NODEFER))s->mask|=bit(sig);
    if(action.flags&SA_RESETHAND)s->actions[sig]=(struct user_action){0};
    r->rsp=sp;
    r->rip=action.handler;
    r->rdi=(unsigned)sig;
    if(action.flags&KILONS_SA_SIGINFO){r->rsi=info_sp;r->rdx=context_sp;}
    r->flags&=~(1UL<<10);
    return true;
}
bool signal_return(struct user_signals *s,const struct vm_space *vm,struct user_context *r) {
    if(!s->depth || !r)return false;
    struct saved_handler *frame=&s->frames[s->depth-1];
    /* Only the fixed libc restorer sequence (mov eax,15; int 0x80) may
     * consume a saved signal frame. A user process must not be able to invoke
     * the private return syscall and manufacture arbitrary register state. */
    if(!frame->restorer || frame->restorer>UINT64_MAX-KILONS_SIGNAL_RESTORER_BYTES ||
       r->rip!=frame->restorer+KILONS_SIGNAL_RESTORER_BYTES)return false;
    struct user_context restored=frame->context;
    uint64_t mask=frame->mask;
    if(frame->context_sp) {
        kilons_ucontext_t user;
        if(!vm || !vm_space_copyin(vm,&user,frame->context_sp,sizeof user))return false;
        const uint64_t *g=user.uc_mcontext.gregs;
        restored.r8=g[0];restored.r9=g[1];restored.r10=g[2];restored.r11=g[3];
        restored.r12=g[4];restored.r13=g[5];restored.r14=g[6];restored.r15=g[7];
        restored.rdi=g[8];restored.rsi=g[9];restored.rbp=g[10];restored.rbx=g[11];
        restored.rdx=g[12];restored.rax=g[13];restored.rcx=g[14];restored.rsp=g[15];
        restored.rip=g[16];restored.flags=g[17];
        /* Never return with kernel selectors, IOPL, NT or VM enabled. */
        if(restored.cs!=0x2b || restored.ss!=0x33 || !restored.rsp ||
           !vm_space_check_execute(vm,restored.rip,1) ||
           !vm_space_check(vm,restored.rsp-1,1,true))return false;
        const uint64_t user_flags=0x0000000000240dd5ULL;
        restored.flags=(restored.flags & user_flags)|0x202;
        mask=blockable(user.uc_sigmask[0]<<1);
    }
    s->depth--;
    *r=restored;
    s->mask=mask;
    return true;
}
