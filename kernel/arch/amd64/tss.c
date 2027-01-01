#include <stdint.h>
#include <stddef.h>
/* Install kernel-owned CS/DS selectors (0x08/0x10).
 * IST1 handles double fault, IST2 page fault. */
struct __attribute__((packed)) tss64 {
    uint32_t reserved0; uint64_t rsp0,rsp1,rsp2; uint64_t reserved1;
    uint64_t ist1,ist2,ist3,ist4,ist5,ist6,ist7;
    uint64_t reserved2; uint16_t reserved3,iomap;
};
struct __attribute__((packed)) gdtr { uint16_t limit; uint64_t base; };
#include <kilons/smp_topology.h>
#include <kilons/smp.h>
#include <kilons/heap.h>
struct cpu_tables {
    uint64_t gdt[7] __attribute__((aligned(16)));
    struct tss64 tss;
    uint8_t df_stack[8192] __attribute__((aligned(16)));
    uint8_t pf_stack[8192] __attribute__((aligned(16)));
};
static struct cpu_tables boot_tables;
static struct cpu_tables *tables[SMP_MAX_CPUS];
bool tss_prepare(unsigned cpu) {
    if(cpu>=SMP_MAX_CPUS)return false;
    if(tables[cpu])return true;
    if(!cpu){tables[0]=&boot_tables;return true;}
    struct cpu_tables *t=kmalloc(sizeof *t);
    if(!t)return false;
    for(size_t i=0;i<sizeof *t;i++)((uint8_t *)t)[i]=0;
    tables[cpu]=t;return true;
}
void tss_init_cpu(unsigned cpu) {
    struct cpu_tables *t=tables[cpu];
    uint64_t *gdt=t->gdt;
    struct tss64 *tss=&t->tss;
    gdt[0]=0;gdt[1]=0x00af9a000000ffffULL;gdt[2]=0x00cf92000000ffffULL;
    tss->ist1=(uint64_t)(uintptr_t)(t->df_stack+sizeof t->df_stack);
    tss->ist2=(uint64_t)(uintptr_t)(t->pf_stack+sizeof t->pf_stack);
    tss->iomap=sizeof *tss;
    uint64_t base=(uint64_t)(uintptr_t)tss,lim=sizeof *tss-1;
    gdt[3]=(lim&0xffff)|((base&0xffffff)<<16)|(0x89ULL<<40)|(((lim>>16)&15)<<48)|(((base>>24)&255)<<56);
    gdt[4]=base>>32;
    gdt[5]=0x00affa000000ffffULL;gdt[6]=0x00cff2000000ffffULL;
    struct gdtr desc={(uint16_t)(7*sizeof(uint64_t)-1),(uint64_t)(uintptr_t)gdt};
    extern void kilons_load_gdt(const struct gdtr *);
    kilons_load_gdt(&desc);
}
void tss_init(void){(void)tss_prepare(0);tss_init_cpu(0);}
void tss_set_rsp0(uint64_t top){tables[smp_cpu_index()]->tss.rsp0=top;}
