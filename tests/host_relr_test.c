#include "../include/elf_relr.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
struct model {uint64_t entries[4],seen[128];unsigned count;};
static int read_word(void *ctx,uint64_t addr,uint64_t *out) {
    struct model *m=ctx;
    if(addr<4096 || addr>=4128 || addr%8)return 0;
    *out=m->entries[(addr-4096)/8];return 1;
}
static int apply(void *ctx,uint64_t addr) {
    struct model *m=ctx;
    if(addr>=1024 || m->count==128)return 0;
    m->seen[m->count++]=addr;return 1;
}
int main(void) {
    struct model m={.entries={64,1|2|8|(UINT64_C(1)<<63),640}};
    assert(elf_relr_walk(&m,4096,24,read_word,apply));
    assert(m.count==5 && m.seen[0]==64 && m.seen[1]==72 &&
           m.seen[2]==88 && m.seen[3]==568 && m.seen[4]==640);
    m=(struct model){.entries={3}};
    assert(!elf_relr_walk(&m,4096,8,read_word,apply));
    m=(struct model){.entries={65,64}};
    assert(!elf_relr_walk(&m,4096,16,read_word,apply));
    m=(struct model){.entries={66}};
    assert(!elf_relr_walk(&m,4096,8,read_word,apply));
    m=(struct model){.entries={4096}};
    assert(!elf_relr_walk(&m,4096,8,read_word,apply));
    m=(struct model){.entries={128,128}};
    assert(!elf_relr_walk(&m,4096,16,read_word,apply));
    assert(!elf_relr_walk(&m,4097,8,read_word,apply));
    assert(!elf_relr_walk(&m,4096,9,read_word,apply));
    assert(!elf_relr_walk(&m,UINT64_MAX-7,16,read_word,apply));
    puts("ELF64 RELR bitmap / malformed / bounds PASS");
}
