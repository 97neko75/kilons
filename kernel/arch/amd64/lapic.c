#include <kilons/amd64_smp.h>
#include <kilons/vm.h>
#include <stdint.h>
#include <kilons/console.h>
#define APIC_BASE_MSR 0x1bU
#define APIC_ENABLE (1ULL<<11)
#define APIC_X2 (1ULL<<10)
#define REG_ID 0x20
#define REG_SVR 0xf0
#define REG_EOI 0xb0
#define REG_ICR_LOW 0x300
#define REG_ICR_HIGH 0x310
#define REG_LVT_TIMER 0x320
#define REG_LINT0 0x350
#define REG_LINT1 0x360
#define REG_INITIAL 0x380
#define REG_DIVIDE 0x3e0
#define DELIVERY_PENDING (1U<<12)
#define VECTOR_TIMER 0xf0
#define VECTOR_TLB 0xf1
static volatile uint32_t *lapic;
static uint64_t base_msr(void) {
    uint32_t lo,hi;__asm__ volatile("rdmsr":"=a"(lo),"=d"(hi):"c"(APIC_BASE_MSR));
    return (uint64_t)hi<<32|lo;
}
static void set_base(uint64_t v) {
    __asm__ volatile("wrmsr"::"c"(APIC_BASE_MSR),"a"((uint32_t)v),"d"((uint32_t)(v>>32)):"memory");
}
static void write_reg(unsigned reg,uint32_t value) {
    lapic[reg/4]=value;
    (void)lapic[REG_ID/4]; /* serialize posted MMIO writes */
}
bool lapic_prepare(void) {
    uint32_t a,b,c,d;
    __asm__ volatile("cpuid":"=a"(a),"=b"(b),"=c"(c),"=d"(d):"a"(1),"c"(0));
    if(!(d&(1U<<9))){console_write("kilons: LAPIC no CPUID APIC\n");return false;}
    uint64_t base=base_msr();
    if(base&APIC_X2){console_write("kilons: LAPIC x2 mode\n");return false;}
    lapic=vm_ioremap(base&UINT64_C(0x000ffffffffff000),4096);
    if(!lapic)console_write("kilons: LAPIC mapping failed\n");
    return lapic!=0;
}
void lapic_init_cpu(bool bootstrap) {
    if(!lapic)return;
    uint64_t base=base_msr();
    if(base&APIC_X2)return;
    set_base(base|APIC_ENABLE);
    write_reg(REG_SVR,0x100|0xff);
    write_reg(REG_LINT0,bootstrap?0x700U:(1U<<16)); /* PIC ExtINT on BSP */
    write_reg(REG_LINT1,1U<<16);
    {
        /* Periodic local preemption. Timing is independent of PIT delivery. */
        write_reg(REG_DIVIDE,3); /* divide by 16 */
        write_reg(REG_LVT_TIMER,(1U<<17)|VECTOR_TIMER);
        write_reg(REG_INITIAL,1000000U);
    }
}
bool lapic_send(uint32_t id,unsigned vector) {
    if(!lapic || id>255 || vector<32 || vector>254)return false;
    unsigned n=0;
    while(lapic[REG_ICR_LOW/4]&DELIVERY_PENDING) {
        if(++n==10000000U)return false;
        __asm__ volatile("pause");
    }
    write_reg(REG_ICR_HIGH,id<<24);
    write_reg(REG_ICR_LOW,vector);
    return true;
}
void lapic_eoi(void){if(lapic)write_reg(REG_EOI,0);}
