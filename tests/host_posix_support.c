/* Host adapters for the POSIX syscall tests. Process state is the real
 * process.c implementation. No user address spaces or signal delivery
 * exist in these hosted fixtures; those paths require a guest test. */
#include <kilons/ring3.h>
#include <kilons/heap.h>
#include <stdlib.h>
void *kmalloc(size_t size) { return malloc(size); }
bool kfree(void *ptr) { free(ptr); return true; }
void ring3_shared_file_write(unsigned dev,uint64_t ino,uint64_t off,const void *data,uint64_t len) {
    (void)dev;(void)ino;(void)off;(void)data;(void)len;
}
bool ring3_signal_ignored_or_blocked(uint32_t pid,int sig) { (void)pid;(void)sig;return false; }
int ring3_terminal_signal(uint32_t pgid,int sig) { (void)pgid;(void)sig;return -1; }
