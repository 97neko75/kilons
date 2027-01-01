#ifndef KILONS_PROCESS_H
#define KILONS_PROCESS_H
#include <stdbool.h>
#include <stdint.h>
#include "../../../include/core_admin.h"
/* Task contexts/CR3 belong to ring3.c; this table retains zombie status. */
enum process_state { PROCESS_FREE=0, PROCESS_READY, PROCESS_RUNNING, PROCESS_BLOCKED, PROCESS_ZOMBIE };
bool process_create_child(uint32_t pid,uint32_t parent);
/* Threads have their own scheduler ID and share the leader's process ID.
 * Thread exits are consumed by join/detach and never by waitpid. */
bool process_create_thread(uint32_t tid,uint32_t caller);
uint32_t process_thread_group(uint32_t tid);
unsigned process_thread_live_count(uint32_t group);
void process_thread_exit(uint32_t tid,uint64_t value);
void process_leader_thread_exit(uint32_t leader,uint64_t value);
int process_thread_join(uint32_t caller,uint32_t target,uint64_t *value);
void process_thread_join_cancel(uint32_t caller,uint32_t target);
int process_thread_detach(uint32_t caller,uint32_t target);
/* Retain the process ID and make the calling thread its sole running task. */
bool process_thread_exec(uint32_t caller);
void process_thread_discard(uint32_t tid);
void process_thread_discard_group(uint32_t leader);
/* Roll back an unpublished READY task when fork fails. */
bool process_abort(uint32_t pid);
bool process_start(uint32_t pid);
bool process_suspend(uint32_t pid);
bool process_block(uint32_t pid);
bool process_wake(uint32_t pid);
bool process_exit(uint32_t pid,int status);
bool process_group_exit(uint32_t leader,int status);
bool process_is_child(uint32_t parent,uint32_t pid);
uint32_t process_parent_of(uint32_t pid);
/* On success collect() returns true; collect_any() returns PID, 0 if
 * children exist but none are zombies, -10 if there are no children. */
bool process_collect(uint32_t parent,uint32_t pid,int *status);
int process_wait_event(uint32_t,int,uint32_t,int *,bool,uint32_t *);
void process_set_name(uint32_t,const char *);
int process_snapshot(unsigned,struct kilons_proc_info *);
void process_note_uid(uint32_t,uint32_t,uint32_t);
/* Return Linux-style encoded getpriority (20 - nice) or a negative errno.
 * which is PRIO_PROCESS, PRIO_PGRP or PRIO_USER. */
int process_priority(uint32_t caller,int which,uint32_t who,bool set,int nice,
                     uint32_t real_uid,uint32_t effective_uid);
int process_wait_events(uint32_t,int,uint32_t,int *,bool,uint32_t *,unsigned);
bool process_is_stopped(uint32_t);
void process_stop(uint32_t,int);
int process_send_signal(uint32_t,int,int,uint32_t,uint32_t,void (*)(uint32_t,int));
int process_job_signal(uint32_t,int,int,uint32_t,uint32_t);
int process_collect_selected(uint32_t parent,int selector,int *status);
int process_collect_group(uint32_t parent,uint32_t group,int *status);
void process_mark_exec(uint32_t pid);
int process_group_id(uint32_t caller,int pid,bool session);
int process_group_session(uint32_t pgid);
int process_set_group(uint32_t caller,int pid,int pgid);
int process_new_session(uint32_t caller);
int process_collect_any(uint32_t parent,int *status);
enum process_state process_state_of(uint32_t pid);
unsigned process_live_count(void);
unsigned process_zombie_count(void);
unsigned process_ready_count(void);
unsigned process_blocked_count(void);
void process_set_reaper(uint32_t pid);
/* CPU time is sampled at the timer interrupt. Child totals are added
 * exactly once when an exited child is reaped. */
void process_account_tick(uint32_t pid,bool system);
bool process_cpu_times(uint32_t pid,uint64_t *user,uint64_t *system,
                       uint64_t *children_user,uint64_t *children_system);
/* Check PID uniqueness, reparenting, zombies and record integrity. */
bool process_validate(void);
#endif
