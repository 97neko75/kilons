#ifndef KILONS_RING3_H
#define KILONS_RING3_H
#include <stdint.h>
#include <stdbool.h>
/* Saved user general registers followed by the CPU iret frame. */
struct user_context {
    uint64_t r15,r14,r13,r12,r11,r10,r9,r8,rdi,rsi,rbp,rbx,rdx,rcx,rax;
    uint64_t rip,cs,flags,rsp,ss;
};
#include <kilons/fpu.h>
void ring3_resume(const struct user_context *ctx,struct fpu_state *fpu);
int ring3_trap_syscall(struct user_context *ctx);
void ring3_on_fault(uint64_t vector,uint64_t error,uint64_t rip,uint64_t address);
void ring3_boot(void) __attribute__((noreturn));
int ring3_fork(const struct user_context *parent_context);
int ring3_execve(uint64_t path,uint64_t argv,uint64_t envp);
long ring3_mmap(uint64_t address,uint64_t length,uint64_t prot,uint64_t flags,uint64_t fd,uint64_t offset);
long ring3_munmap(uint64_t address,uint64_t length);
long ring3_mprotect(uint64_t address,uint64_t length,uint64_t prot);
long ring3_msync(uint64_t address,uint64_t length,uint64_t flags);
void ring3_shared_file_write(unsigned device,uint64_t inode,uint64_t offset,
                             const void *data,uint64_t length);
/* Keep ordinary file reads coherent with stores through MAP_SHARED. */
void ring3_shared_file_read(unsigned device,uint64_t inode,uint64_t offset,
                            void *data,uint64_t length);
void ring3_shared_file_truncate(unsigned device,uint64_t inode,uint64_t size);
int ring3_wait_status(uint32_t caller,int child,int *status);
/* Deliver a line-discipline signal to every member of a foreground group. */
int ring3_terminal_signal(uint32_t pgid,int sig);
bool ring3_signal_ignored_or_blocked(uint32_t pid,int sig);
void ring3_account_tick(bool system);
/* Called on each local timer interrupt while user code is running. */
bool ring3_timer_slice(void);
/* Called by IRQ0 only for a frame that interrupted CPL3. */
bool ring3_preempt(const uint64_t *regs,uint64_t rip,uint64_t cs,
                   uint64_t flags,uint64_t rsp,uint64_t ss);
#endif
