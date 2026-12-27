#include <errno.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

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

static void *payload(struct block *block) { return (char *)block+BLOCK_HEADER; }

static void split(struct block *block,size_t size)
{
    if(block->size-size<BLOCK_HEADER+ALIGNMENT)return;
    struct block *rest=(struct block *)((char *)payload(block)+size);
    *rest=(struct block){block->next,block->size-size-BLOCK_HEADER,1};
    block->next=rest;
    block->size=size;
}

void *malloc(size_t size)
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

void free(void *ptr)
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

void *calloc(size_t count,size_t size)
{
    if(size && count>SIZE_MAX/size){errno=ENOMEM;return NULL;}
    size*=count;
    void *ptr=malloc(size);
    if(ptr)memset(ptr,0,size);
    return ptr;
}

void *realloc(void *ptr,size_t size)
{
    if(!ptr)return malloc(size);
    if(!size){free(ptr);return NULL;}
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
    void *next=malloc(size);
    if(!next)return NULL;
    memcpy(next,ptr,block->size);
    free(ptr);
    return next;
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
