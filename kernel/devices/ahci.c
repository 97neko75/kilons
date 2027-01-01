#include <kilons/ahci.h>
#include <kilons/block.h>
#include <kilons/memory.h>
#include <kilons/vm.h>
#include <stddef.h>

/* AHCI 1.x, one command slot and one page-sized DMA bounce buffer per port.
 * The supported platform is cache-coherent AMD64 without an IOMMU. */
#ifndef AHCI_POLL_LIMIT
#define AHCI_POLL_LIMIT 10000000U
#endif
#define AHCI_CONTROLLERS 4U
#define AHCI_PORTS 32U
#define AHCI_GLOBAL_SIZE 0x100U
#define AHCI_PORT_BASE 0x100U
#define AHCI_PORT_SIZE 0x80U
#define AHCI_PAGE 4096U
#define AHCI_FIS_OFFSET 0x400U
#define AHCI_TABLE_OFFSET 0x500U
#define AHCI_PRDT_OFFSET 0x580U

#define HBA_CAP 0x00U
#define HBA_GHC 0x04U
#define HBA_PI 0x0cU
#define HBA_VS 0x10U
#define HBA_CAP2 0x24U
#define HBA_BOHC 0x28U
#define HBA_AE (1U<<31)
#define HBA_IE (1U<<1)
#define HBA_S64A (1U<<31)
#define HBA_BOH 1U
#define BOHC_BOS 1U
#define BOHC_OOS (1U<<1)
#define BOHC_OOC (1U<<3) /* W1C */
#define BOHC_BB (1U<<4)
#define P_CLB 0x00U
#define P_CLBU 0x04U
#define P_FB 0x08U
#define P_FBU 0x0cU
#define P_IS 0x10U
#define P_IE 0x14U
#define P_CMD 0x18U
#define P_TFD 0x20U
#define P_SIG 0x24U
#define P_SSTS 0x28U
#define P_SERR 0x30U
#define P_SACT 0x34U
#define P_CI 0x38U
#define CMD_ST 1U
#define CMD_FRE (1U<<4)
#define CMD_FR (1U<<14)
#define CMD_CR (1U<<15)
#define IS_FATAL ((1U<<30)|(1U<<29)|(1U<<28)|(1U<<27)|(1U<<24))
#define TFD_ERR 1U
#define TFD_DRQ (1U<<3)
#define TFD_DF (1U<<5)
#define TFD_BSY (1U<<7)
#define SATA_SIG 0x00000101U
#define ATA_IDENTIFY 0xecU
#define ATA_READ_DMA 0xc8U
#define ATA_WRITE_DMA 0xcaU
#define ATA_READ_DMA_EXT 0x25U
#define ATA_WRITE_DMA_EXT 0x35U
#define ATA_FLUSH 0xe7U
#define ATA_FLUSH_EXT 0xeaU

#ifdef KILONS_AHCI_TEST
extern uint32_t ahci_test_read32(volatile uint32_t *);
extern void ahci_test_write32(volatile uint32_t *,uint32_t);
#define reg_read ahci_test_read32
#define reg_write ahci_test_write32
#else
static uint32_t reg_read(volatile uint32_t *p) {return *p;}
static void reg_write(volatile uint32_t *p,uint32_t v) {*p=v;}
#endif
struct ahci_controller;
struct ahci_port {
    struct ahci_controller *controller;
    volatile uint32_t *regs;
    uint64_t control_phys,data_phys;
    uint8_t *control,*data;
    struct ahci_identify info;
    uint32_t old_clb,old_clbu,old_fb,old_fbu,old_ie,old_cmd;
    unsigned lock;
    bool armed,online,registered,quarantined,writable;
};
struct ahci_controller {
    struct pci_address address;
    volatile uint32_t *regs;
    size_t map_size;
    uint32_t ports,old_ghc,old_bohc;
    uint16_t old_command;
    bool used,wide,handed_off,ghc_changed;
    struct ahci_port port[AHCI_PORTS];
};
static struct ahci_controller controllers[AHCI_CONTROLLERS];
static unsigned registration_lock;

static void relax_cpu(void) {__asm__ volatile("pause" ::: "memory");}
static void dma_barrier(void) {__atomic_thread_fence(__ATOMIC_SEQ_CST);}
static volatile uint32_t *reg(volatile uint32_t *base,unsigned off) {
    return base+off/4;
}
static uint32_t rd(volatile uint32_t *base,unsigned off) {return reg_read(reg(base,off));}
static void wr(volatile uint32_t *base,unsigned off,uint32_t v) {reg_write(reg(base,off),v);}
static void clear_bytes(void *p,size_t n) {
    uint8_t *b=p;while(n--)*b++=0;
}
static void copy_bytes(void *dst,const void *src,size_t n) {
    uint8_t *d=dst;const uint8_t *s=src;while(n--)*d++=*s++;
}
static uint16_t word(const uint8_t *p,unsigned n) {
    return (uint16_t)(p[2*n]|((uint16_t)p[2*n+1]<<8));
}
bool ahci_decode_identify(const uint8_t data[512],struct ahci_identify *out) {
    if(!data || !out)return false;
    uint16_t w0=word(data,0),cap=word(data,49),cmd=word(data,83),ss=word(data,106);
    if((w0&0x8000U) || (cap&0x0300U)!=0x0300U)return false;
    unsigned sector_size=512;
    if((ss&0xc000U)==0x4000U && (ss&(1U<<12))) {
        uint32_t words=(uint32_t)word(data,117)|((uint32_t)word(data,118)<<16);
        if(words!=256U && words!=2048U)return false;
        sector_size=words*2U;
    }
    bool valid=(cmd&0xc000U)==0x4000U;
    bool ext=valid && (cmd&(1U<<10));
    uint64_t sectors=0;
    if(ext) {
        for(unsigned i=0;i<4;i++)sectors|=(uint64_t)word(data,100+i)<<(16*i);
        if(!sectors || sectors>(UINT64_C(1)<<48))return false;
    } else {
        sectors=(uint32_t)word(data,60)|((uint32_t)word(data,61)<<16);
        if(!sectors || sectors>0x10000000U)return false;
    }
    struct ahci_identify info={.sectors=sectors,.sector_size=sector_size,.lba48=ext,
        .flush=valid && (cmd&(1U<<12)),.flush_ext=valid && ext && (cmd&(1U<<13))};
    unsigned n=0;
    for(unsigned i=27;i<=46;i++) {
        uint16_t w=word(data,i);
        char chars[2]={(char)(w>>8),(char)w};
        for(unsigned j=0;j<2;j++)info.model[n++]=(chars[j]>=32 && chars[j]<127)?chars[j]:' ';
    }
    while(n && info.model[n-1]==' ')n--;
    info.model[n]=0;*out=info;return true;
}
static bool wait_mask(volatile uint32_t *base,unsigned off,uint32_t mask,uint32_t value) {
    for(unsigned i=0;i<AHCI_POLL_LIMIT;i++) {
        uint32_t v=rd(base,off);
        if(v==UINT32_MAX)return false;
        if((v&mask)==value)return true;
        relax_cpu();
    }
    return false;
}
static bool stop_engine(struct ahci_port *p) {
    uint32_t cmd=rd(p->regs,P_CMD);
    if(cmd==UINT32_MAX)return false;
    wr(p->regs,P_CMD,cmd&~CMD_ST);
    if(!wait_mask(p->regs,P_CMD,CMD_CR,0))return false;
    cmd=rd(p->regs,P_CMD);
    wr(p->regs,P_CMD,cmd&~CMD_FRE);
    return wait_mask(p->regs,P_CMD,CMD_FR,0);
}
static bool start_engine(struct ahci_port *p) {
    if(!wait_mask(p->regs,P_CMD,CMD_CR,0))return false;
    uint32_t cmd=rd(p->regs,P_CMD);
    if(cmd==UINT32_MAX)return false;
    wr(p->regs,P_CMD,cmd|CMD_FRE);
    cmd=rd(p->regs,P_CMD);
    if(cmd==UINT32_MAX)return false;
    wr(p->regs,P_CMD,cmd|CMD_ST);
    return true;
}
static bool alloc_dma(struct ahci_port *p) {
    uint64_t *phys[2]={&p->control_phys,&p->data_phys};
    uint8_t **virt[2]={&p->control,&p->data};
    for(unsigned i=0;i<2;i++) {
        uint64_t a=p->controller->wide?page_alloc():page_alloc_below(UINT64_C(1)<<32);
        if(!a || (a&(AHCI_PAGE-1)) || (!p->controller->wide && a>UINT32_MAX)) {
            if(a)(void)page_free(a);
            return false;
        }
        *phys[i]=a;*virt[i]=memory_phys_ptr(a);
        if(!*virt[i])return false;
        clear_bytes(*virt[i],AHCI_PAGE);
    }
    return true;
}
static void free_dma(struct ahci_port *p) {
    if(p->control_phys)(void)page_free(p->control_phys);
    if(p->data_phys)(void)page_free(p->data_phys);
    p->control_phys=p->data_phys=0;p->control=p->data=NULL;
}
/* All addresses refer to independent, page-aligned physical frames. */
static bool issue(struct ahci_port *p,uint8_t command,uint64_t lba,unsigned sectors,
                  unsigned bytes,bool write,bool ext) {
    if(!p->armed || bytes>AHCI_PAGE || (bytes && !p->data) ||
       !wait_mask(p->regs,P_TFD,TFD_BSY|TFD_DRQ,0) ||
       !wait_mask(p->regs,P_CI,UINT32_MAX,0) || !wait_mask(p->regs,P_SACT,UINT32_MAX,0))
        return false;
    clear_bytes(p->control,32);
    clear_bytes(p->control+AHCI_TABLE_OFFSET,0x90);
    uint32_t *header=(uint32_t *)p->control;
    header[0]=5U|(write?(1U<<6):0)|(bytes?(1U<<16):0);
    header[2]=(uint32_t)(p->control_phys+AHCI_TABLE_OFFSET);
    header[3]=(uint32_t)((p->control_phys+AHCI_TABLE_OFFSET)>>32);
    uint8_t *fis=p->control+AHCI_TABLE_OFFSET;
    fis[0]=0x27;fis[1]=0x80;fis[2]=command;
    if(command!=ATA_IDENTIFY) {
        fis[7]=(uint8_t)(0x40U|(!ext?(unsigned)(lba>>24)&15U:0));
        fis[4]=(uint8_t)lba;fis[5]=(uint8_t)(lba>>8);fis[6]=(uint8_t)(lba>>16);
        if(ext){fis[8]=(uint8_t)(lba>>24);fis[9]=(uint8_t)(lba>>32);fis[10]=(uint8_t)(lba>>40);}
        fis[12]=(uint8_t)sectors;fis[13]=ext?(uint8_t)(sectors>>8):0;
    }
    if(bytes) {
        uint32_t *prdt=(uint32_t *)(p->control+AHCI_PRDT_OFFSET);
        prdt[0]=(uint32_t)p->data_phys;prdt[1]=(uint32_t)(p->data_phys>>32);
        prdt[3]=bytes-1;
    }
    wr(p->regs,P_IS,UINT32_MAX);wr(p->regs,P_SERR,UINT32_MAX);
    dma_barrier();wr(p->regs,P_CI,1);
    for(unsigned i=0;i<AHCI_POLL_LIMIT;i++) {
        uint32_t is=rd(p->regs,P_IS),ci=rd(p->regs,P_CI);
        if(is==UINT32_MAX || ci==UINT32_MAX || (is&IS_FATAL))return false;
        if(!(ci&1U)) {
            dma_barrier();
            uint32_t tfd=rd(p->regs,P_TFD);
            return tfd!=UINT32_MAX && !(tfd&(TFD_ERR|TFD_DF|TFD_BSY|TFD_DRQ)) &&
                   (!bytes || header[1]==bytes);
        }
        relax_cpu();
    }
    return false;
}
static void restore_command(struct ahci_port *p) {
    uint32_t cmd=rd(p->regs,P_CMD);
    if(cmd==UINT32_MAX)return;
    wr(p->regs,P_CMD,(cmd&~(CMD_ST|CMD_FRE))|(p->old_cmd&CMD_FRE));
    if(p->old_cmd&CMD_ST) {
        cmd=rd(p->regs,P_CMD);
        if(cmd!=UINT32_MAX)wr(p->regs,P_CMD,cmd|CMD_ST);
    }
}
/* A controller that cannot stop may still DMA. Keep its pages pinned and
 * retain the mapping instead of returning them to the physical allocator. */
static void release_failed_port(struct ahci_port *p) {
    if(p->armed) {
        if(!stop_engine(p) || !wait_mask(p->regs,P_CI,UINT32_MAX,0) ||
           !wait_mask(p->regs,P_SACT,UINT32_MAX,0)) {
            p->online=false;p->quarantined=true;return;
        }
        wr(p->regs,P_CLB,p->old_clb);wr(p->regs,P_CLBU,p->old_clbu);
        wr(p->regs,P_FB,p->old_fb);wr(p->regs,P_FBU,p->old_fbu);
        wr(p->regs,P_IE,p->old_ie);
        p->armed=false;
    }
    restore_command(p);
    free_dma(p);
    clear_bytes(p,sizeof *p);
}
static void offline(struct ahci_port *p) {
    p->online=false;
    if(!stop_engine(p))p->quarantined=true;
    /* Registered block callbacks may still refer to this port. Keep its
     * storage and DMA pages until the system shuts down. */
}
static bool transfer(struct ahci_port *p,uint64_t lba,void *buffer,bool write) {
    if(!p || !buffer || __atomic_exchange_n(&p->lock,1,__ATOMIC_ACQUIRE))return false;
    bool ok=false;
    if(p->online && lba<p->info.sectors && (!write || p->writable)) {
        uint8_t command=p->info.lba48?(write?ATA_WRITE_DMA_EXT:ATA_READ_DMA_EXT):
                                          (write?ATA_WRITE_DMA:ATA_READ_DMA);
        if(write)copy_bytes(p->data,buffer,p->info.sector_size);
        ok=issue(p,command,lba,1,p->info.sector_size,write,p->info.lba48);
        if(ok && !write)copy_bytes(buffer,p->data,p->info.sector_size);
        if(!ok)offline(p);
    }
    __atomic_store_n(&p->lock,0,__ATOMIC_RELEASE);
    return ok;
}
static bool disk_read(void *ctx,uint64_t lba,void *out) {
    return transfer(ctx,lba,out,false);
}
static bool disk_write(void *ctx,uint64_t lba,const void *in) {
    return transfer(ctx,lba,(void *)in,true);
}
static bool disk_flush(void *ctx) {
    struct ahci_port *p=ctx;
    if(!p || __atomic_exchange_n(&p->lock,1,__ATOMIC_ACQUIRE))return false;
    bool ok=false;
    if(p->online && (p->info.flush_ext || p->info.flush)) {
        bool ext=p->info.flush_ext;
        ok=issue(p,ext?ATA_FLUSH_EXT:ATA_FLUSH,0,0,0,false,ext);
        if(!ok)offline(p);
    }
    __atomic_store_n(&p->lock,0,__ATOMIC_RELEASE);
    return ok;
}
static bool same_address(struct pci_address a,struct pci_address b) {
    return a.bus==b.bus && a.device==b.device && a.function==b.function;
}
static void close_controller(struct ahci_controller *c) {
    if(c->regs) {
        uint32_t ghc=rd(c->regs,HBA_GHC);
        if(c->ghc_changed && ghc!=UINT32_MAX)
            wr(c->regs,HBA_GHC,(ghc&~(HBA_AE|HBA_IE|1U))|(c->old_ghc&(HBA_AE|HBA_IE)));
        if(c->handed_off) {
            uint32_t bohc=rd(c->regs,HBA_BOHC);
            if(bohc!=UINT32_MAX)wr(c->regs,HBA_BOHC,(bohc&~(BOHC_OOS|BOHC_OOC))|(c->old_bohc&BOHC_OOS));
        }
        (void)vm_iounmap((void *)c->regs,c->map_size);
    }
    pci_write16(c->address,4,c->old_command);
    clear_bytes(c,sizeof *c);
}
static bool controller_busy(const struct ahci_controller *c) {
    for(unsigned i=0;i<AHCI_PORTS;i++)
        if(c->port[i].registered || c->port[i].quarantined || c->port[i].armed)return true;
    return false;
}
static bool open_controller(struct ahci_controller *c,const struct pci_device *d) {
    struct pci_bar bar=pci_get_bar(d,5);
    if((bar.kind!=PCI_BAR_MEM32 && bar.kind!=PCI_BAR_MEM64) || !bar.address ||
       d->class_code!=PCI_CLASS_STORAGE || d->subclass!=6 || d->interface!=1)return false;
    c->address=d->address;c->old_command=pci_read16(d->address,4);
    if(c->old_command==UINT16_MAX)return false;
    c->used=true;
    if(!pci_enable(d,PCI_COMMAND_MEMORY))goto fail;
    volatile uint32_t *head=vm_ioremap(bar.address,AHCI_GLOBAL_SIZE);
    if(!head)goto fail;
    uint32_t cap=rd(head,HBA_CAP),ports=rd(head,HBA_PI),version=rd(head,HBA_VS);
    (void)vm_iounmap((void *)head,AHCI_GLOBAL_SIZE);
    if(cap==UINT32_MAX || !ports || version==UINT32_MAX || !version)goto fail;
    unsigned last=31;
    while(!(ports&(1U<<last)))last--;
    size_t length=AHCI_PORT_BASE+(size_t)(last+1)*AHCI_PORT_SIZE;
    if(bar.address>UINT64_MAX-length)goto fail;
    c->regs=vm_ioremap(bar.address,length);c->map_size=length;
    if(!c->regs)goto fail;
    c->old_ghc=rd(c->regs,HBA_GHC);
    if(c->old_ghc==UINT32_MAX || (c->old_ghc&1U) || rd(c->regs,HBA_PI)!=ports)goto fail_mapped;
    c->ports=ports;c->wide=(cap&HBA_S64A)!=0;
    c->ghc_changed=true;
    wr(c->regs,HBA_GHC,(c->old_ghc|HBA_AE)&~HBA_IE);
    if(!wait_mask(c->regs,HBA_GHC,HBA_AE,HBA_AE))goto fail_mapped;
    if(version>=0x00010200U && (rd(c->regs,HBA_CAP2)&HBA_BOH)) {
        c->old_bohc=rd(c->regs,HBA_BOHC);
        if(c->old_bohc==UINT32_MAX)goto fail_mapped;
        if(!(c->old_bohc&BOHC_OOS)) {
            c->handed_off=true;
            wr(c->regs,HBA_BOHC,(c->old_bohc&~BOHC_OOC)|BOHC_OOS);
        }
        if(!wait_mask(c->regs,HBA_BOHC,BOHC_BOS|BOHC_BB,0))goto fail_mapped;
    }
    if(!pci_enable(d,PCI_COMMAND_MEMORY|PCI_COMMAND_BUS_MASTER))goto fail_mapped;
    return true;
fail_mapped:
    close_controller(c);return false;
fail:
    pci_write16(c->address,4,c->old_command);
    clear_bytes(c,sizeof *c);return false;
}
static struct ahci_controller *get_controller(const struct pci_device *d) {
    struct ahci_controller *free_slot=NULL;
    for(unsigned i=0;i<AHCI_CONTROLLERS;i++) {
        struct ahci_controller *c=&controllers[i];
        if(c->used && same_address(c->address,d->address))return c;
        if(!c->used && !free_slot)free_slot=c;
    }
    return free_slot && open_controller(free_slot,d)?free_slot:NULL;
}
static bool prepare_port(struct ahci_controller *c,unsigned index) {
    struct ahci_port *p=&c->port[index];
    volatile uint32_t *r=reg(c->regs,AHCI_PORT_BASE+index*AHCI_PORT_SIZE);
    uint32_t status=rd(r,P_SSTS);
    /* Only claim an established SATA link. No reset or spin-up is issued. */
    if(status==UINT32_MAX || (status&15U)!=3U || ((status>>8)&15U)!=1U || rd(r,P_SIG)!=SATA_SIG)
        return false;
    p->controller=c;p->regs=r;
    p->old_cmd=rd(r,P_CMD);p->old_clb=rd(r,P_CLB);p->old_clbu=rd(r,P_CLBU);
    p->old_fb=rd(r,P_FB);p->old_fbu=rd(r,P_FBU);p->old_ie=rd(r,P_IE);
    if(p->old_cmd==UINT32_MAX || !stop_engine(p)) {
        if(p->old_cmd!=UINT32_MAX)restore_command(p);
        clear_bytes(p,sizeof *p);return false;
    }
    if(!wait_mask(r,P_CI,UINT32_MAX,0) || !wait_mask(r,P_SACT,UINT32_MAX,0) || !alloc_dma(p)) {
        release_failed_port(p);return false;
    }
    wr(r,P_IE,0);
    uint64_t clb=p->control_phys,fb=clb+AHCI_FIS_OFFSET;
    wr(r,P_CLB,(uint32_t)clb);wr(r,P_CLBU,(uint32_t)(clb>>32));
    wr(r,P_FB,(uint32_t)fb);wr(r,P_FBU,(uint32_t)(fb>>32));
    p->armed=true;
    if(!start_engine(p) || !issue(p,ATA_IDENTIFY,0,0,512,false,false) ||
       !ahci_decode_identify(p->data,&p->info)) {
        release_failed_port(p);return false;
    }
    return true;
}
static int register_port(const struct pci_device *d,unsigned index,bool writable) {
    if(!d || index>=AHCI_PORTS || __atomic_exchange_n(&registration_lock,1,__ATOMIC_ACQUIRE))return -1;
    int id=-1;
    struct ahci_controller *c=get_controller(d);
    if(!c)goto out;
    struct ahci_port *p=&c->port[index];
    if(!(c->ports&(1U<<index)) || p->registered || p->quarantined || p->armed)goto cleanup;
    if(!prepare_port(c,index))goto cleanup;
    if(writable && !p->info.flush && !p->info.flush_ext) {
        release_failed_port(p);goto cleanup;
    }
    p->writable=writable;p->online=true;
    struct block_native_device disk={p->info.sectors,p->info.sector_size,disk_read,writable?disk_write:NULL,p};
    id=block_register_native(&disk);
    if(id<0){p->online=false;release_failed_port(p);goto cleanup;}
    p->registered=true;
    if(p->info.flush || p->info.flush_ext) {
        /* A valid block ID accepts a flush callback. If that contract ever
         * fails, keep the registered device offline and retain its pages. */
        if(!block_set_flush(id,disk_flush,p)){offline(p);id=-1;}
    }
cleanup:
    if(!controller_busy(c))close_controller(c);
out:
    __atomic_store_n(&registration_lock,0,__ATOMIC_RELEASE);
    return id;
}
int ahci_register_block(const struct pci_device *d,unsigned port) {return register_port(d,port,false);}
int ahci_register_writable_block(const struct pci_device *d,unsigned port) {return register_port(d,port,true);}
