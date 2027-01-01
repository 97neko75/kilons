#include <kilons/checked.h>
#include <kilons/process.h>
#include <kilons/rwlock.h>
#include <kilons/heap.h>
#include <stddef.h>

/* Process records are protected by an IRQ-saving reader/writer lock. The dispatcher
 * lock, when held, precedes this lock, which precedes the heap lock. Callbacks
 * must run outside the process lock because they can query process records. */
static kilons_rwlock_t process_lock=KILONS_RWLOCK_INIT;
struct process_record {
    uint32_t uid,saved_uid;
    char name[64];
    uint64_t user_ticks,system_ticks,children_user_ticks,children_system_ticks;
    uint32_t pid,parent,pgid,sid,group,joiner;
    uint64_t thread_value;
    bool execed,stopped,stop_event,continue_event;
    bool detached,thread_done,thread_joined;
    enum process_state state;
    int status,stop_signal,nice;
};
#if defined(KILONS_HOST_TEST) && !defined(KILONS_PROCESS_HOST_GROW)
/* Host fault tests keep a deterministic bounded table. The kernel table
 * below expands as processes are created and returns failure on ENOMEM. */
#define PROCESS_TEST_SLOTS 16U
static struct process_record test_records[PROCESS_TEST_SLOTS];
static struct process_record *records=test_records;
static unsigned process_capacity=PROCESS_TEST_SLOTS;
#else
static struct process_record *records;
static unsigned process_capacity;
static bool process_grow_locked(void) {
    unsigned next=process_capacity?process_capacity*2U:16U;
    size_t bytes;
    if(next<process_capacity || kilons_mul_size((size_t)next,sizeof(*records),&bytes))return false;
    struct process_record *grown=kmalloc(bytes);
    if(!grown)return false;
    for(unsigned i=0;i<process_capacity;i++)grown[i]=records[i];
    for(unsigned i=process_capacity;i<next;i++)grown[i]=(struct process_record){0};
    struct process_record *previous=records;
    records=grown;
    process_capacity=next;
    if(previous)(void)kfree(previous);
    return true;
}
#endif
static uint32_t reaper;

static struct process_record *find_locked(uint32_t pid) {
    if(!pid)return NULL;
    for(unsigned i=0;i<process_capacity;i++)
        if(records[i].state!=PROCESS_FREE && records[i].pid==pid)return &records[i];
    return NULL;
}
static void clear_record(struct process_record *p) { *p=(struct process_record){0}; }
static uint64_t add_ticks(uint64_t a,uint64_t b) {
    return UINT64_MAX-a<b?UINT64_MAX:a+b;
}
/* Called under the process-table IRQ guard, only for a consumed zombie.
 * A child may itself have reaped children before exiting. */
static void reap_record(struct process_record *p) {
    struct process_record *parent=find_locked(p->parent);
    if(parent) {
        parent->children_user_ticks=add_ticks(parent->children_user_ticks,
            add_ticks(p->user_ticks,p->children_user_ticks));
        parent->children_system_ticks=add_ticks(parent->children_system_ticks,
            add_ticks(p->system_ticks,p->children_system_ticks));
    }
    clear_record(p);
}
void process_account_tick(uint32_t pid,bool system) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    if(p && p->state==PROCESS_RUNNING) {
        uint64_t *count=system?&p->system_ticks:&p->user_ticks;
        *count=add_ticks(*count,1);
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
bool process_cpu_times(uint32_t pid,uint64_t *user,uint64_t *system,
                       uint64_t *children_user,uint64_t *children_system) {
    if(!user || !system || !children_user || !children_system)return false;
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    const struct process_record *p=find_locked(pid);
    bool ok=p!=NULL;
    if(ok) {
        *user=p->user_ticks;*system=p->system_ticks;
        *children_user=p->children_user_ticks;*children_system=p->children_system_ticks;
    }
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return ok;
}
static bool can_adopt(uint32_t pid,uint32_t dying) {
    struct process_record *p=find_locked(pid);
    return pid && pid!=dying && p && p->state!=PROCESS_ZOMBIE;
}
/* Rehome children exactly once whenever a parent is removed, whether by a
 * normal exit or an unpublished task rollback. Dead orphans without a living
 * reaper cannot ever be wait()ed, so reclaim just their zombie records. */
static void orphan_children(uint32_t dying) {
    uint32_t adopt=can_adopt(reaper,dying)?reaper:0;
    for(unsigned i=0;i<process_capacity;i++) {
        struct process_record *child=&records[i];
        if(child->state==PROCESS_FREE || child->parent!=dying)continue;
        if(adopt)child->parent=adopt;
        else if(child->state==PROCESS_ZOMBIE)clear_record(child);
        else child->parent=0;
    }
}
void process_set_reaper(uint32_t pid) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    reaper=can_adopt(pid,0)?pid:0;
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
bool process_abort(uint32_t pid) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    bool ok=p && p->state==PROCESS_READY;
    if(ok) {
        if(reaper==pid)reaper=0;
        orphan_children(pid);
        clear_record(p);
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return ok;
}
static bool create_child_locked(uint32_t pid,uint32_t parent) {
    bool ok=false;
    if(!pid || find_locked(pid))goto out;
    struct process_record *ancestor=find_locked(parent);
    if(parent && (!ancestor || ancestor->state==PROCESS_ZOMBIE))goto out;
    uint32_t uid=ancestor?ancestor->uid:1000;
    uint32_t saved_uid=ancestor?ancestor->saved_uid:1000;
    uint32_t pgid=ancestor?ancestor->pgid:pid;
    uint32_t sid=ancestor?ancestor->sid:pid;
    unsigned slot=process_capacity;
    for(unsigned i=0;i<process_capacity;i++)if(records[i].state==PROCESS_FREE) {
        slot=i;break;
    }
    if(slot==process_capacity) {
#if defined(KILONS_HOST_TEST) && !defined(KILONS_PROCESS_HOST_GROW)
        goto out;
#else
        unsigned previous_capacity=process_capacity;
        if(!process_grow_locked())goto out;
        slot=previous_capacity;
        /* Growing replaces the record array. */
        ancestor=find_locked(parent);
#endif
    }
    if(slot<process_capacity) {
        records[slot]=(struct process_record){.pid=pid,.parent=parent,.group=pid,.state=PROCESS_READY,
            .uid=uid,.saved_uid=saved_uid,.pgid=pgid,.sid=sid,.nice=ancestor?ancestor->nice:0};
        const char *name=ancestor?ancestor->name:"init";
        unsigned n=0;while(n+1<sizeof records[slot].name && name[n]){records[slot].name[n]=name[n];n++;}
        ok=true;
    }
out:
    return ok;
}
bool process_create_child(uint32_t pid,uint32_t parent) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    bool ok=create_child_locked(pid,parent);
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return ok;
}
uint32_t process_thread_group(uint32_t tid) {
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(tid);
    uint32_t group=p?p->group:0;
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return group;
}
bool process_create_thread(uint32_t tid,uint32_t caller) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *self=find_locked(caller);
    uint32_t group=self?self->group:0;
    bool ok=group && create_child_locked(tid,group);
    if(ok)find_locked(tid)->group=group;
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return ok;
}
unsigned process_thread_live_count(uint32_t group) {
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    unsigned count=0;
    for(unsigned i=0;i<process_capacity;i++) {
        const struct process_record *p=&records[i];
        if(p->state!=PROCESS_FREE && p->state!=PROCESS_ZOMBIE &&
           p->group==group && !p->thread_done)count++;
    }
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return count;
}
/* Release claims held by a thread which is leaving before its join completes. */
static void cancel_thread_joins(uint32_t tid) {
    for(unsigned i=0;i<process_capacity;i++)
        if(records[i].joiner==tid)records[i].joiner=0;
}
void process_thread_exit(uint32_t tid,uint64_t value) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(tid);
    if(p && p->group!=tid && p->state==PROCESS_RUNNING) {
        cancel_thread_joins(tid);
        p->thread_done=true;
        p->thread_value=value;
        if(p->detached)clear_record(p);
        else p->state=PROCESS_ZOMBIE;
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
void process_leader_thread_exit(uint32_t leader,uint64_t value) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(leader);
    if(p && p->group==leader) {
        cancel_thread_joins(leader);
        p->thread_done=true;
        p->thread_value=value;
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
/* 1 means joined, 0 means the caller must sleep. One joiner owns a target. */
int process_thread_join(uint32_t caller,uint32_t target,uint64_t *value) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *self=find_locked(caller),*p=find_locked(target);
    int rc=-3;
    if(!self || !p || self->group!=p->group)goto out;
    if(caller==target){rc=-35;goto out;}
    if(p->detached || p->thread_joined || (p->joiner && p->joiner!=caller)) {
        rc=-22;goto out;
    }
    p->joiner=caller;
    if(!p->thread_done){rc=0;goto out;}
    if(value)*value=p->thread_value;
    if(p->pid==p->group) {
        p->thread_joined=true;p->joiner=0;
    } else clear_record(p);
    rc=1;
out:
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return rc;
}
void process_thread_join_cancel(uint32_t caller,uint32_t target) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(target);
    if(p && p->joiner==caller)p->joiner=0;
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
bool process_thread_exec(uint32_t caller) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *self=find_locked(caller);
    struct process_record *leader=self?find_locked(self->group):NULL;
    bool ok=self && self->state==PROCESS_RUNNING && leader && leader->pid==leader->group;
    if(ok) {
        uint32_t group=leader->pid;
        for(unsigned i=0;i<process_capacity;i++) {
            struct process_record *p=&records[i];
            if(p->state!=PROCESS_FREE && p->group==group && p->pid!=group)
                clear_record(p);
        }
        cancel_thread_joins(group);
        leader->state=PROCESS_RUNNING;
        leader->thread_done=leader->thread_joined=leader->detached=false;
        leader->thread_value=0;leader->joiner=0;
        leader->stopped=leader->stop_event=leader->continue_event=false;
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return ok;
}
int process_thread_detach(uint32_t caller,uint32_t target) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *self=find_locked(caller),*p=find_locked(target);
    int rc=-3;
    if(self && p && self->group==p->group) {
        if(p->detached || p->thread_joined || p->joiner)rc=-22;
        else {
            p->detached=true;
            if(p->thread_done && p->pid!=p->group)clear_record(p);
            rc=0;
        }
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return rc;
}
void process_thread_discard(uint32_t tid) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(tid);
    if(p && p->group!=tid) {
        cancel_thread_joins(tid);
        clear_record(p);
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
void process_thread_discard_group(uint32_t leader) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    for(unsigned i=0;i<process_capacity;i++) {
        struct process_record *p=&records[i];
        if(p->state!=PROCESS_FREE && p->group==leader && p->pid!=leader)
            clear_record(p);
    }
    cancel_thread_joins(leader);
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
static bool transition(uint32_t pid,enum process_state from,enum process_state to) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    bool ok=p && p->state==from;
    if(ok)p->state=to;
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return ok;
}
bool process_start(uint32_t pid) {return transition(pid,PROCESS_READY,PROCESS_RUNNING);}
bool process_suspend(uint32_t pid) {return transition(pid,PROCESS_RUNNING,PROCESS_READY);}
bool process_block(uint32_t pid) {return transition(pid,PROCESS_RUNNING,PROCESS_BLOCKED);}
bool process_wake(uint32_t pid) {return transition(pid,PROCESS_BLOCKED,PROCESS_READY);}
bool process_exit(uint32_t pid,int status) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    bool ok=p && p->state==PROCESS_RUNNING;
    if(ok) {
        p->status=status;
        p->state=PROCESS_ZOMBIE;
        if(reaper==pid)reaper=0;
        orphan_children(pid);
        if(p->parent==0)clear_record(p);
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return ok;
}
/* A fatal signal or _exit from any thread terminates the whole process.
 * The leader may currently be blocked or ready. */
bool process_group_exit(uint32_t leader,int status) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(leader);
    bool ok=p && p->group==leader && p->state!=PROCESS_ZOMBIE;
    if(ok) {
        cancel_thread_joins(leader);
        p->status=status;
        p->state=PROCESS_ZOMBIE;
        if(reaper==leader)reaper=0;
        orphan_children(leader);
        if(!p->parent)clear_record(p);
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return ok;
}
bool process_is_child(uint32_t parent,uint32_t pid) {
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    bool yes=p && p->group==p->pid && p->parent==parent;
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return yes;
}
uint32_t process_parent_of(uint32_t pid) {
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    uint32_t result=p?p->parent:0;
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return result;
}
bool process_collect(uint32_t parent,uint32_t pid,int *status) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    bool ok=parent!=0 && status && p && p->group==p->pid &&
            p->parent==parent && p->state==PROCESS_ZOMBIE;
    if(ok){*status=p->status;reap_record(p);}
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return ok;
}
int process_wait_events(uint32_t parent,int selector,uint32_t group,int *status,bool peek,uint32_t *uid,unsigned events) {
    if(!status || !parent)return -10;
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    int result=-10;
    struct process_record *caller=find_locked(parent);
    if(!caller){kilons_write_unlock_irqrestore(&process_lock,flags);return result;}
    if(selector==0 && group==0)group=caller->pgid;
    if(selector< -1)group=(uint32_t)(-(int64_t)selector);
    for(unsigned i=0;i<process_capacity;i++) {
        struct process_record *p=&records[i];
        if(p->state==PROCESS_FREE || p->group!=p->pid || p->parent!=parent)continue;
        if(selector>0 && p->pid!=(unsigned)selector)continue;
        if((selector==0 || selector< -1) && p->pgid!=group)continue;
        if(result==-10)result=0;  /* has child, but may still be running */
        if(p->state!=PROCESS_ZOMBIE && ((p->stop_event && (events&2)) || (p->continue_event && (events&4)))) {
            result=(int)p->pid;
            if(uid)*uid=p->uid;
            if(p->stop_event && (events&2)) {
                *status=(p->stop_signal<<8)|127;
                if(!peek)p->stop_event=false;
            } else {
                *status=0xffff;
                if(!peek)p->continue_event=false;
            }
            break;
        }
        if(p->state==PROCESS_ZOMBIE && (events&1)) {
            result=(int)p->pid;
            *status=p->status;
            if(uid)*uid=p->uid;
            if(!peek)reap_record(p);
            break;
        }
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return result;
}
int process_wait_event(uint32_t parent,int selector,uint32_t group,int *status,bool peek,uint32_t *uid) {
    return process_wait_events(parent,selector,group,status,peek,uid,1);
}
bool process_is_stopped(uint32_t pid) {
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    bool stopped=p && p->stopped;
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return stopped;
}
void process_stop(uint32_t pid,int sig) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    if(p && !p->stopped) {
        p->stopped=true;
        p->stop_signal=sig;
        p->stop_event=true;
        p->continue_event=false;
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
int process_send_signal(uint32_t caller,int target,int sig,uint32_t real,uint32_t effective,
                        void (*queue)(uint32_t,int)) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *self=find_locked(caller);
    if(!self){kilons_write_unlock_irqrestore(&process_lock,flags);return -3;}
    uint32_t caller_group=self->pgid,caller_session=self->sid;
    int rc=-3;
    for(unsigned i=0;i<process_capacity;i++) {
        struct process_record *p=&records[i];
        if(p->state==PROCESS_FREE)continue;
        /* Process-directed signals are delivered once per process. */
        if(target<=0 && p->group!=p->pid)continue;
        if(target>0 && (uint32_t)target!=p->pid)continue;
        if(!target && p->pgid!=caller_group)continue;
        if(target< -1 && p->pgid!=(uint32_t)(-(int64_t)target))continue;
        if(target==-1 && p->pid==1)continue;
        if(effective && real!=p->uid && effective!=p->uid &&
           real!=p->saved_uid && effective!=p->saved_uid && !(sig==18 && p->sid==caller_session)) {
            if(rc==-3)rc=-1;
            continue;
        }
        rc=0;
        if(p->state==PROCESS_ZOMBIE)continue;
        if(sig==9)p->stopped=false;
        if(sig && queue) {
            uint32_t pid=p->pid;
            kilons_write_unlock_irqrestore(&process_lock,flags);
            queue(pid,sig);
            flags=kilons_write_lock_irqsave(&process_lock);
            /* The callback can query the table, and another CPU may have
             * reaped or moved the array while the lock was released. */
            p=find_locked(pid);
            if(!p || p->state==PROCESS_ZOMBIE)continue;
        }
        if(sig==19 && !p->stopped) {
            p->stopped=true;p->stop_signal=sig;p->stop_event=true;p->continue_event=false;
        } else if(sig==18 && p->stopped) {
            p->stopped=false;p->continue_event=true;p->stop_event=false;
        }
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return rc;
}
int process_job_signal(uint32_t caller,int target,int sig,uint32_t real,uint32_t effective) {
    if(sig!=0 && sig!=19 && sig!=18)return -22;
    return process_send_signal(caller,target,sig,real,effective,NULL);
}
int process_collect_selected(uint32_t parent,int selector,int *status) {
    return process_wait_event(parent,selector,0,status,false,0);
}
int process_collect_group(uint32_t parent,uint32_t group,int *status) {
    return process_wait_event(parent,0,group,status,false,0);
}
int process_collect_any(uint32_t parent,int *status) {
    return process_collect_selected(parent,-1,status);
}
void process_set_name(uint32_t pid,const char *path) {
    if(!path)return;
    const char *name=path;
    for(const char *p=path;*p;p++)if(*p=='/' && p[1])name=p+1;
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    if(p) {
        unsigned n=0;while(n+1<sizeof p->name && name[n]){p->name[n]=name[n];n++;}
        p->name[n]=0;
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
/* Index is a table slot, not a PID. Threads are represented by their leader. */
int process_snapshot(unsigned index,struct kilons_proc_info *out) {
    if(!out)return -1;
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    int result=0;
    for(unsigned i=index;i<process_capacity;i++) {
        const struct process_record *p=&records[i];
        if(p->state==PROCESS_FREE || p->group!=p->pid)continue;
        *out=(struct kilons_proc_info){.pid=p->pid,.ppid=p->parent,.uid=p->uid,
            .state=p->stopped?5U:(unsigned)p->state,
            .user_ticks=p->user_ticks,.system_ticks=p->system_ticks};
        for(unsigned j=0;j<sizeof out->name;j++)out->name[j]=p->name[j];
        result=(int)i+1;break;
    }
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return result;
}
void process_note_uid(uint32_t pid,uint32_t uid,uint32_t saved) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *record=find_locked(pid);
    if(record){record->uid=uid;record->saved_uid=saved;}
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
int process_priority(uint32_t caller,int which,uint32_t who,bool set,int nice,
                     uint32_t real_uid,uint32_t effective_uid) {
    if(which<0 || which>2)return -22;
    if(set && (nice < -20 || nice > 19))nice=nice < -20?-20:19;
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *self=find_locked(caller);
    if(!self){kilons_write_unlock_irqrestore(&process_lock,flags);return -3;}
    uint32_t id=who?who:(which==0?caller:which==1?self->pgid:self->uid);
    int best=20; bool found=false;
    /* Check all targets before changing any of them. */
    for(unsigned pass=0;pass<(set?2U:1U);pass++) {
        for(unsigned i=0;i<process_capacity;i++) {
            struct process_record *p=&records[i];
            if(p->state==PROCESS_FREE || p->state==PROCESS_ZOMBIE)continue;
            bool match=which==0?p->pid==id:which==1?p->pgid==id:p->uid==id;
            if(!match)continue;
            found=true;
            if(!set){if(p->nice<best)best=p->nice;continue;}
            if(pass==0) {
                if(effective_uid && effective_uid!=p->uid && real_uid!=p->uid) {
                    kilons_write_unlock_irqrestore(&process_lock,flags);return -1;
                }
                if(effective_uid && nice<p->nice) {
                    kilons_write_unlock_irqrestore(&process_lock,flags);return -13;
                }
            } else p->nice=nice;
        }
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return !found?-3:set?0:20-best;
}
void process_mark_exec(uint32_t pid) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    if(p)p->execed=true;
    kilons_write_unlock_irqrestore(&process_lock,flags);
}
static struct process_record *group_locked(uint32_t pgid) {
    for(unsigned i=0;i<process_capacity;i++)
        if(records[i].state!=PROCESS_FREE && records[i].pgid==pgid)return &records[i];
    return NULL;
}
int process_group_session(uint32_t pgid) {
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    struct process_record *p=group_locked(pgid);
    int sid=p?(int)p->sid:-3;
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return sid;
}
int process_group_id(uint32_t caller,int pid,bool session) {
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid?(uint32_t)pid:caller);
    int result=p?(int)(session?p->sid:p->pgid):-3;
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return result;
}
int process_set_group(uint32_t caller,int pid,int pgid) {
    if(pgid<0)return -22;
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid?(uint32_t)pid:caller);
    struct process_record *self=find_locked(caller);
    int rc=0;
    if(!self || !p || (p!=self && p->parent!=caller))rc=-3;
    else if(p!=self && p->execed)rc=-13;
    else if(p->sid!=self->sid || p->pid==p->sid)rc=-1;
    else {
        unsigned group=pgid?(unsigned)pgid:p->pid;
        struct process_record *member=group_locked(group);
        if(group!=p->pid && (!member || member->sid!=self->sid))rc=-1;
        else p->pgid=group;
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return rc;
}
int process_new_session(uint32_t pid) {
    uint64_t flags=kilons_write_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    int rc=-1;
    if(p && !group_locked(pid)) {
        p->sid=p->pgid=pid;
        rc=(int)pid;
    }
    kilons_write_unlock_irqrestore(&process_lock,flags);
    return rc;
}
enum process_state process_state_of(uint32_t pid) {
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    struct process_record *p=find_locked(pid);
    enum process_state state=p?p->state:PROCESS_FREE;
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return state;
}
static unsigned count_states(unsigned mask) {
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    unsigned n=0;
    for(unsigned i=0;i<process_capacity;i++)
        if(mask & (1U<<records[i].state))n++;
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return n;
}
unsigned process_live_count(void) {
    return count_states((1U<<PROCESS_READY)|(1U<<PROCESS_RUNNING)|(1U<<PROCESS_BLOCKED));
}
unsigned process_zombie_count(void) {return count_states(1U<<PROCESS_ZOMBIE);}
unsigned process_ready_count(void) {return count_states(1U<<PROCESS_READY);}
unsigned process_blocked_count(void) {return count_states(1U<<PROCESS_BLOCKED);}

/* Verify process-state invariants independently of caller-facing state
 * transitions. The process table grows with demand, so exhaustive checking
 * covers every allocated record and catches stale PID/parent relationships. */
bool process_validate(void) {
    uint64_t flags=kilons_read_lock_irqsave(&process_lock);
    bool ok=true;
    if(reaper && !can_adopt(reaper,0))ok=false;
    for(unsigned i=0;i<process_capacity && ok;i++) {
        const struct process_record *p=&records[i];
        if(p->state==PROCESS_FREE) {
            if(p->pid || p->parent || p->status)ok=false;
            continue;
        }
        if(p->state<PROCESS_READY || p->state>PROCESS_ZOMBIE ||
           !p->pid || p->pid==p->parent ||
           (p->state==PROCESS_ZOMBIE && !p->parent)) {ok=false;break;}
        if(p->parent) {
            const struct process_record *parent=find_locked(p->parent);
            if(!parent || parent->state==PROCESS_ZOMBIE) {ok=false;break;}
        }
        for(unsigned j=i+1;j<process_capacity;j++)
            if(records[j].state!=PROCESS_FREE && records[j].pid==p->pid)
                {ok=false;break;}
    }
    kilons_read_unlock_irqrestore(&process_lock,flags);
    return ok;
}
