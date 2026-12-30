#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include "../../include/tls_abi.h"
#include "syscall_internal.h"

struct block {
    struct block *next;
    size_t size;
    int available;
};

struct arena {
    struct arena *next;
    size_t size;
    struct block *first;
};

#define ALIGNMENT _Alignof(max_align_t)
#define BLOCK_HEADER ((sizeof(struct block)+ALIGNMENT-1)&~(ALIGNMENT-1))
#define ARENA_HEADER ((sizeof(struct arena)+ALIGNMENT-1)&~(ALIGNMENT-1))

static struct arena *arenas;
static unsigned arena_lock;
static void lock_arenas(void) {
    while(__atomic_exchange_n(&arena_lock,1,__ATOMIC_ACQUIRE))
        (void)k_syscall3(KILONS_SYS_FUTEX_WAIT,(long)&arena_lock,1,0);
}
static void unlock_arenas(void) {
    __atomic_store_n(&arena_lock,0,__ATOMIC_RELEASE);
    (void)k_syscall3(KILONS_SYS_FUTEX_WAKE,(long)&arena_lock,1,0);
}
void k_malloc_before_fork(void) {lock_arenas();}
void k_malloc_after_parent_fork(void) {unlock_arenas();}
/* The fork child has only the calling thread. */
void k_malloc_after_fork(void) {__atomic_store_n(&arena_lock,0,__ATOMIC_RELAXED);}

static void *payload(struct block *block) { return (char *)block+BLOCK_HEADER; }

static void split(struct block *block,size_t size)
{
    if(block->size-size<BLOCK_HEADER+ALIGNMENT)return;
    struct block *rest=(struct block *)((char *)payload(block)+size);
    *rest=(struct block){block->next,block->size-size-BLOCK_HEADER,1};
    block->next=rest;
    block->size=size;
}

static void *malloc_unlocked(size_t size)
{
    if(!size)size=1;
    if(size>SIZE_MAX-(ALIGNMENT-1)){errno=ENOMEM;return NULL;}
    size=(size+ALIGNMENT-1)&~(ALIGNMENT-1);
    for(struct arena *arena=arenas;arena;arena=arena->next) {
        for(struct block *block=arena->first;block;block=block->next) {
            if(!block->available || block->size<size)continue;
            split(block,size);
            block->available=0;
            return payload(block);
        }
    }
    size_t page=(size_t)sysconf(_SC_PAGESIZE);
    if(size>SIZE_MAX-ARENA_HEADER-BLOCK_HEADER-(page-1)){errno=ENOMEM;return NULL;}
    size_t bytes=(ARENA_HEADER+BLOCK_HEADER+size+page-1)&~(page-1);
    struct arena *arena=mmap(NULL,bytes,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0);
    if(arena==MAP_FAILED){errno=ENOMEM;return NULL;}
    struct block *block=(struct block *)((char *)arena+ARENA_HEADER);
    *arena=(struct arena){arenas,bytes,block};
    *block=(struct block){NULL,bytes-ARENA_HEADER-BLOCK_HEADER,0};
    arenas=arena;
    split(block,size);
    return payload(block);
}

static void free_unlocked(void *ptr)
{
    if(!ptr)return;
    int saved=errno;
    struct arena **link=&arenas;
    for(;*link;link=&(*link)->next) {
        struct arena *arena=*link;
        struct block *previous=NULL;
        for(struct block *block=arena->first;block;previous=block,block=block->next) {
            if(payload(block)!=ptr)continue;
            block->available=1;
            if(block->next && block->next->available) {
                block->size+=BLOCK_HEADER+block->next->size;
                block->next=block->next->next;
            }
            if(previous && previous->available) {
                previous->size+=BLOCK_HEADER+block->size;
                previous->next=block->next;
            }
            if(arena->first->available && !arena->first->next) {
                struct arena *next=arena->next;
                if(!munmap(arena,arena->size))*link=next;
            }
            errno=saved;
            return;
        }
    }
}

void *malloc(size_t size) {
    lock_arenas();
    void *result=malloc_unlocked(size);
    unlock_arenas();return result;
}
void free(void *ptr) {
    if(!ptr)return;
    lock_arenas();free_unlocked(ptr);unlock_arenas();
}

/* Carve an aligned block from a normal allocation. Both pieces retain
 * ordinary block headers, so free and realloc need no special pointer form. */
static void *aligned_unlocked(size_t alignment,size_t size)
{
    if(alignment<sizeof(void *) || (alignment&(alignment-1))) {
        errno=EINVAL;return NULL;
    }
    if(alignment<=ALIGNMENT)return malloc_unlocked(size);
    if(alignment>SIZE_MAX-BLOCK_HEADER || size>SIZE_MAX-alignment-BLOCK_HEADER) {
        errno=ENOMEM;return NULL;
    }
    void *raw=malloc_unlocked(size+alignment+BLOCK_HEADER);
    if(!raw)return NULL;
    struct block *first=(struct block *)((char *)raw-BLOCK_HEADER);
    uintptr_t start=(uintptr_t)raw;
    uintptr_t aligned=(start+alignment-1)&~(uintptr_t)(alignment-1);
    size_t prefix=aligned-start;
    if(prefix && prefix<BLOCK_HEADER+ALIGNMENT) {
        aligned+=alignment;prefix=aligned-start;
    }
    if(!prefix) {split(first,((size?size:1)+ALIGNMENT-1)&~(ALIGNMENT-1));return raw;}
    struct block *chosen=(struct block *)(aligned-BLOCK_HEADER);
    *chosen=(struct block){first->next,first->size-prefix,0};
    first->size=prefix-BLOCK_HEADER;
    first->next=chosen;
    first->available=1;
    size_t rounded=((size?size:1)+ALIGNMENT-1)&~(ALIGNMENT-1);
    split(chosen,rounded);
    return (void *)aligned;
}
void *aligned_alloc(size_t alignment,size_t size)
{
    if(!alignment || size%alignment) {errno=EINVAL;return NULL;}
    lock_arenas();
    void *p=aligned_unlocked(alignment,size);
    unlock_arenas();return p;
}
int posix_memalign(void **out,size_t alignment,size_t size)
{
    if(!out || alignment<sizeof(void *) || (alignment&(alignment-1)))return EINVAL;
    int saved=errno;
    lock_arenas();
    void *p=aligned_unlocked(alignment,size);
    unlock_arenas();
    errno=saved;
    if(!p)return ENOMEM;
    *out=p;return 0;
}

void *calloc(size_t count,size_t size)
{
    if(size && count>SIZE_MAX/size){errno=ENOMEM;return NULL;}
    size*=count;
    void *ptr=malloc(size);
    if(ptr)memset(ptr,0,size);
    return ptr;
}

static void *realloc_unlocked(void *ptr,size_t size)
{
    if(!ptr)return malloc_unlocked(size);
    if(!size){free_unlocked(ptr);return NULL;}
    struct block *block=(struct block *)((char *)ptr-BLOCK_HEADER);
    if(size>SIZE_MAX-(ALIGNMENT-1)){errno=ENOMEM;return NULL;}
    size_t aligned=(size+ALIGNMENT-1)&~(ALIGNMENT-1);
    if(block->size>=size)return ptr;
    if(block->next && block->next->available &&
       block->size+BLOCK_HEADER+block->next->size>=aligned) {
        block->size+=BLOCK_HEADER+block->next->size;
        block->next=block->next->next;
        split(block,aligned);
        return ptr;
    }
    void *next=malloc_unlocked(size);
    if(!next)return NULL;
    memcpy(next,ptr,block->size);
    free_unlocked(ptr);
    return next;
}
void *realloc(void *ptr,size_t size) {
    lock_arenas();
    void *result=realloc_unlocked(ptr,size);
    unlock_arenas();return result;
}

char *strndup(const char *str,size_t count)
{
    size_t n=strnlen(str,count);
    if(n==SIZE_MAX){errno=ENOMEM;return NULL;}
    char *copy=malloc(n+1);
    if(copy){memcpy(copy,str,n);copy[n]=0;}
    return copy;
}

char *strdup(const char *str) { return strndup(str,SIZE_MAX); }

void *reallocarray(void *ptr,size_t count,size_t size)
{
    if(size && count>SIZE_MAX/size){errno=ENOMEM;return NULL;}
    return realloc(ptr,count*size);
}
