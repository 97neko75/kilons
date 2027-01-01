/* Intel ICH AC'97 PCM input and output. Coherent AMD64 DMA, no IOMMU.
 * A bounded descriptor ring is polled by the user dispatcher. */
#include <kilons/ac97.h>
#include <kilons/pci.h>
#include <kilons/memory.h>
#include <kilons/kerrno.h>
#include <kilons/irq_guard.h>
#include "../../include/sys/soundcard.h"

#define BDL_COUNT 32U
#define BUFFERS 8U
#define BUFFER_BYTES 4096U
#define PO_BDBAR 0x10U
#define PO_CIV 0x14U
#define PO_LVI 0x15U
#define PO_SR 0x16U
#define PO_CR 0x1bU
#define GLOB_CNT 0x2cU
#define SR_DCH 1U
#define SR_LVBCI 4U
#define SR_BCIS 8U
#define SR_FIFOE 16U
#define CR_RUN 1U
#define CR_RESET 2U
struct descriptor {uint32_t address;uint16_t samples,control;} __attribute__((packed));
_Static_assert(sizeof(struct descriptor)==8,"AC97 descriptor size");
struct controller {
    uint16_t mixer,io;
    uint64_t bdl_phys,phys[BUFFERS];
    volatile struct descriptor *bdl;
    uint8_t *buffer[BUFFERS];
    unsigned head,tail,count,partial_count;
    uint8_t partial[4];
    int volume,pcm;
    bool active,claimed,running,failed,draining;
};

/* PCM input uses its own bus-master channel and DMA pages. Descriptors are
 * consumed once per batch, so unread samples cannot be overwritten. */
struct capture_state {
    uint64_t bdl_phys,phys[BUFFERS];
    volatile struct descriptor *bdl;
    uint8_t *buffer[BUFFERS];
    unsigned head,tail,queued,completed,offset;
    bool claimed,running,failed,unsafe,halted;
};
#define AC97_MAX_DEVICES 4U
struct audio_unit {
    struct controller output;
    struct capture_state input;
    int source,gain;
};
static struct audio_unit units[AC97_MAX_DEVICES];
static struct audio_unit *selected=&units[0];
static unsigned unit_count;
#define card (selected->output)
#define capture (selected->input)
#define record_source (selected->source)
#define record_gain (selected->gain)
#ifdef KILONS_AC97_TEST
#define read8 ac97_test_in8
#define read16 ac97_test_in16
#define read32 ac97_test_in32
#define write8 ac97_test_out8
#define write16 ac97_test_out16
#define write32 ac97_test_out32
#else
static uint8_t read8(uint16_t p){uint8_t v;__asm__ volatile("inb %1,%0":"=a"(v):"Nd"(p));return v;}
static uint16_t read16(uint16_t p){uint16_t v;__asm__ volatile("inw %1,%0":"=a"(v):"Nd"(p));return v;}
static uint32_t read32(uint16_t p){uint32_t v;__asm__ volatile("inl %1,%0":"=a"(v):"Nd"(p));return v;}
static void write8(uint16_t p,uint8_t v){__asm__ volatile("outb %0,%1"::"a"(v),"Nd"(p):"memory");}
static void write16(uint16_t p,uint16_t v){__asm__ volatile("outw %0,%1"::"a"(v),"Nd"(p):"memory");}
static void write32(uint16_t p,uint32_t v){__asm__ volatile("outl %0,%1"::"a"(v),"Nd"(p):"memory");}
#endif
static void barrier(void){__atomic_thread_fence(__ATOMIC_SEQ_CST);}
static void clear(void *p,size_t n){uint8_t *q=p;while(n--)*q++=0;}
static void copy(void *d,const void *s,size_t n){uint8_t *a=d;const uint8_t *b=s;while(n--)*a++=*b++;}
static bool reset_at(uint16_t base) {
    write8(base+0x0b,0);
    write8(base+0x0b,CR_RESET);
    for(unsigned i=0;i<10000;i++)if(!(read8(base+0x0b)&CR_RESET)) {
        write16(base+6,SR_LVBCI|SR_BCIS|SR_FIFOE);
        return true;
    }
    return false;
}
static bool reset_channel(void) {return reset_at(card.io+0x10);}
static void discard_pages(void) {
    if(card.bdl_phys)page_free(card.bdl_phys);
    for(unsigned i=0;i<BUFFERS;i++)if(card.phys[i])page_free(card.phys[i]);
}
static bool attach(const struct pci_device *dev) {
    struct pci_bar m=pci_get_bar(dev,0),io=pci_get_bar(dev,1);
    if(m.kind!=PCI_BAR_IO || io.kind!=PCI_BAR_IO || !m.address || !io.address ||
       m.address>0xff80 || io.address>0xffc0)return false;
    card=(struct controller){0};card.mixer=(uint16_t)m.address;card.io=(uint16_t)io.address;
    uint16_t command=pci_read16(dev->address,4);
    if(command==UINT16_MAX)return false;
    if(!pci_update_command(dev->address,PCI_COMMAND_BUS_MASTER,PCI_COMMAND_IO)) {
        pci_write16(dev->address,4,(uint16_t)(command&~PCI_COMMAND_BUS_MASTER));
        return false;
    }
    /* Do not give the controller access to our DMA pages until both channels
     * are reset and all allocations have succeeded. */
    /* Cold reset deassertion, then wait for the primary codec ready bit. */
    write32(card.io+GLOB_CNT,read32(card.io+GLOB_CNT)|2U);
    bool ready=false;
    for(unsigned i=0;i<100000;i++) {
        uint32_t status=read32(card.io+0x30);
        if(status==UINT32_MAX)break;
        if(status&0x100U){ready=true;break;}
    }
    if(!ready || !reset_channel() || !reset_at(card.io))goto fail;
    write16(card.mixer,0); /* codec reset */
    write16(card.mixer+0x02,0x0808); /* master volume */
    write16(card.mixer+0x18,0x0808); /* PCM out volume */
    write16(card.mixer+0x1a,0); /* microphone record source */
    write16(card.mixer+0x1c,0x0b0b); /* record gain */
    record_source=SOUND_MASK_MIC;record_gain=75|(75<<8);
    card.volume=card.pcm=74|(74<<8);
    card.bdl_phys=page_alloc_below(UINT64_C(1)<<32);
    if(!card.bdl_phys || card.bdl_phys>UINT32_MAX)goto fail;
    card.bdl=memory_phys_ptr(card.bdl_phys);
    if(!card.bdl)goto fail;
    clear((void *)card.bdl,PAGE_SIZE);
    for(unsigned i=0;i<BUFFERS;i++) {
        card.phys[i]=page_alloc_below(UINT64_C(1)<<32);
        if(!card.phys[i] || card.phys[i]>UINT32_MAX)goto fail;
        card.buffer[i]=memory_phys_ptr(card.phys[i]);
        if(!card.buffer[i])goto fail;
    }
    for(unsigned i=0;i<BDL_COUNT;i++)card.bdl[i].address=(uint32_t)card.phys[i%BUFFERS];
    barrier();
    if(!pci_enable(dev,PCI_COMMAND_BUS_MASTER))goto fail;
    card.active=true;return true;
fail:
    /* No BDL address has been published to the device at this point. */
    (void)pci_update_command(dev->address,PCI_COMMAND_BUS_MASTER,0);
    pci_write16(dev->address,4,(uint16_t)(command&~PCI_COMMAND_BUS_MASTER));
    discard_pages();card=(struct controller){0};return false;
}
static void capture_free(void) {
    if(capture.bdl_phys)page_free(capture.bdl_phys);
    for(unsigned i=0;i<BUFFERS;i++)if(capture.phys[i])page_free(capture.phys[i]);
    capture=(struct capture_state){0};
}
static void capture_start(void) {
    capture.head=capture.completed=capture.offset=0;
    capture.tail=capture.queued=BUFFERS;capture.halted=false;
    barrier();
    write32(card.io,(uint32_t)capture.bdl_phys);
    write8(card.io+5,BUFFERS-1);
    write8(card.io+0x0b,CR_RUN);
    capture.running=true;
}
static void capture_poll(void) {
    if(!capture.claimed || !capture.running)return;
    uint16_t status=read16(card.io+6);
    if(status&SR_FIFOE) {
        if(!reset_at(card.io))capture.unsafe=true;
        capture.running=false;capture.failed=true;return;
    }
    if((status&SR_DCH) && ((status&SR_LVBCI) || capture.halted)) {
        barrier();capture.completed=capture.queued;capture.halted=true;
        write16(card.io+6,SR_LVBCI|SR_BCIS);
        return;
    }
    /* A newly extended list may still be halted while the controller
     * fetches the next descriptor. Its CIV is not yet a completion. */
    if(status&SR_DCH)return;
    unsigned current=read8(card.io+4)&31U;
    unsigned complete=(current+BDL_COUNT-capture.head)%BDL_COUNT;
    if(complete>capture.queued || complete<capture.completed) {
        if(!reset_at(card.io))capture.unsafe=true;
        capture.running=false;capture.failed=true;return;
    }
    barrier();capture.completed=complete;
    if(status&SR_BCIS)write16(card.io+6,SR_BCIS);
}
bool ac97_capture_claim(void) {
    uint64_t f=kilons_irq_save();
    if(!card.active || capture.claimed || capture.unsafe || !reset_at(card.io)) {
        kilons_irq_restore(f);return false;
    }
    capture.bdl_phys=page_alloc_below(UINT64_C(1)<<32);
    if(!capture.bdl_phys || capture.bdl_phys>UINT32_MAX)goto fail;
    capture.bdl=memory_phys_ptr(capture.bdl_phys);
    if(!capture.bdl)goto fail;
    clear((void *)capture.bdl,PAGE_SIZE);
    for(unsigned i=0;i<BUFFERS;i++) {
        capture.phys[i]=page_alloc_below(UINT64_C(1)<<32);
        if(!capture.phys[i] || capture.phys[i]>UINT32_MAX)goto fail;
        capture.buffer[i]=memory_phys_ptr(capture.phys[i]);
        if(!capture.buffer[i])goto fail;
    }
    for(unsigned i=0;i<BDL_COUNT;i++)
        capture.bdl[i]=(struct descriptor){(uint32_t)capture.phys[i%BUFFERS],BUFFER_BYTES/2,0x8000};
    capture.claimed=true;capture_start();kilons_irq_restore(f);return true;
fail:
    capture_free();kilons_irq_restore(f);return false;
}
void ac97_capture_release(void) {
    uint64_t f=kilons_irq_save();
    if(capture.claimed) {
        capture.claimed=false;
        if(reset_at(card.io))capture_free();
        else {capture.running=false;capture.unsafe=true;}
    }
    kilons_irq_restore(f);
}
bool ac97_capture_ready(void) {
    capture_poll();
    return capture.claimed && (capture.failed || capture.completed);
}
int ac97_capture_read(void *out,size_t n) {
    if(!capture.claimed || capture.failed)return -K_EIO;
    if(!out && n)return -K_EFAULT;
    capture_poll();
    if(capture.failed)return -K_EIO;
    if(!n)return 0;
    if(!capture.completed)return -K_EAGAIN;
    size_t done=0;uint8_t *p=out;
    while(done<n && capture.completed) {
        size_t part=BUFFER_BYTES-capture.offset;
        if(part>n-done)part=n-done;
        copy(p+done,capture.buffer[capture.head%BUFFERS]+capture.offset,part);
        done+=part;capture.offset+=(unsigned)part;
        if(capture.offset==BUFFER_BYTES) {
            capture.offset=0;capture.head=(capture.head+1)%BDL_COUNT;
            capture.completed--;capture.queued--;
            /* Only re-arm a buffer after the reader has consumed it. */
            barrier();write8(card.io+5,(uint8_t)capture.tail);
            capture.halted=false;
            capture.tail=(capture.tail+1)%BDL_COUNT;capture.queued++;
        }
    }
    return (int)done;
}
int ac97_capture_control(unsigned long request,void *arg) {
    if(!capture.claimed)return -K_EIO;
    capture_poll();
    if(request==SNDCTL_DSP_RESET) {
        if(!reset_at(card.io)){capture.unsafe=true;capture.failed=true;return -K_EIO;}
        capture.failed=false;capture_start();return 0;
    }
    if(!arg)return -K_EFAULT;
    int *value=arg;
    switch(request) {
    case SNDCTL_DSP_GETISPACE: {
        unsigned bytes=capture.completed*BUFFER_BYTES-capture.offset;
        *(audio_buf_info *)arg=(audio_buf_info){(int)(bytes/BUFFER_BYTES),BUFFERS,BUFFER_BYTES,(int)bytes};
        return 0;
    }
    case SNDCTL_DSP_GETFMTS:case SNDCTL_DSP_SETFMT:*value=AFMT_S16_LE;return 0;
    case SNDCTL_DSP_CHANNELS:*value=2;return 0;
    case SNDCTL_DSP_STEREO:*value=1;return 0;
    case SNDCTL_DSP_SPEED:*value=48000;return 0;
    case SNDCTL_DSP_GETBLKSIZE:*value=BUFFER_BYTES;return 0;
    case SNDCTL_DSP_GETCAPS:*value=0;return 0;
    default:return -K_ENOTTY;
    }
}
bool ac97_available(void){return card.active;}
bool ac97_claim(void) {
    ac97_poll();
    uint64_t f=kilons_irq_save();
    bool ok=card.active && !card.claimed && !card.draining;
    if(ok){card.claimed=true;card.failed=false;card.head=card.tail=card.count=card.partial_count=0;}
    kilons_irq_restore(f);return ok;
}
void ac97_poll(void) {
    if(!card.active || !card.running)return;
    uint16_t status=read16(card.io+PO_SR);
    if(status&SR_FIFOE) {
        if(!reset_channel())card.active=false;
        card.running=card.draining=false;card.count=card.partial_count=0;card.failed=true;return;
    }
    if((status&(SR_DCH|SR_LVBCI))==(SR_DCH|SR_LVBCI)) {
        write8(card.io+PO_CR,0);
        write16(card.io+PO_SR,SR_LVBCI|SR_BCIS);
        card.running=card.draining=false;card.count=0;card.head=card.tail=0;return;
    }
    unsigned current=read8(card.io+PO_CIV)&31U;
    while(card.count && card.head!=current) {
        card.head=(card.head+1)%BDL_COUNT;card.count--;
    }
    if(status&SR_BCIS)write16(card.io+PO_SR,SR_BCIS);
}
bool ac97_writable(void) {
    ac97_poll();return card.active && card.claimed && (card.failed || card.count<BUFFERS);
}
static void submit(const uint8_t *data,unsigned n) {
    unsigned index=card.tail,slot=index%BUFFERS;
    copy(card.buffer[slot],data,n);
    card.bdl[index].samples=(uint16_t)(n/2);
    card.bdl[index].control=0x8000; /* interrupt on completion, no IRQ enabled */
    barrier();
    if(!card.running) {
        if(!reset_channel()){card.failed=true;return;}
        write32(card.io+PO_BDBAR,(uint32_t)card.bdl_phys);
        write8(card.io+PO_LVI,(uint8_t)index);
        write8(card.io+PO_CR,CR_RUN);
        card.running=true;card.head=index;
    } else write8(card.io+PO_LVI,(uint8_t)index);
    card.tail=(index+1)%BDL_COUNT;card.count++;
}
int ac97_write(const void *data,size_t n) {
    if(!card.active || !card.claimed || card.failed)return -K_EIO;
    if(!data && n)return -K_EFAULT;
    const uint8_t *p=data;size_t done=0;
    ac97_poll();
    while(done<n && card.count<BUFFERS && !card.failed) {
        if(card.partial_count) {
            while(card.partial_count<4 && done<n)card.partial[card.partial_count++]=p[done++];
            if(card.partial_count<4)break;
            submit(card.partial,4);
            if(card.failed)break;
            card.partial_count=0;
        } else {
            size_t take=n-done;if(take>BUFFER_BYTES)take=BUFFER_BYTES;
            size_t aligned=take&~(size_t)3;
            if(aligned) {
                submit(p+done,(unsigned)aligned);
                if(card.failed)break;
                done+=aligned;
            } else {
                while(done<n)card.partial[card.partial_count++]=p[done++];
            }
        }
    }
    if(done)return (int)done;
    return card.failed?-K_EIO:n?-K_EAGAIN:0;
}
static int volume_set(uint16_t reg,int value) {
    unsigned l=(unsigned)value&255U,r=((unsigned)value>>8)&255U;
    if(l>100)l=100;
    if(r>100)r=100;
    unsigned a=((100-l)*31+50)/100,b=((100-r)*31+50)/100;
    write16(card.mixer+reg,(uint16_t)((!l && !r?0x8000U:0U)|(a<<8)|b));
    return (int)(l|(r<<8));
}
static int post(void) {
    if(card.failed)return -K_EIO;
    if(card.partial_count) {
        if(card.count>=BUFFERS)return -K_EAGAIN;
        while(card.partial_count<4)card.partial[card.partial_count++]=0;
        submit(card.partial,4);
        if(card.failed)return -K_EIO;
        card.partial_count=0;
    }
    return 0;
}
void ac97_release(void) {
    if(!card.claimed)return;
    /* Preserve queued samples after the final close. A new writer cannot
     * acquire the device until the hardware has drained the old stream. */
    int rc=post();
    card.claimed=false;
    if(rc<0 || card.failed) {
        if(!reset_channel())card.active=false;
        card.running=card.draining=false;card.count=card.partial_count=0;
    } else card.draining=card.running;
}
int ac97_control(unsigned long request,void *arg) {
    if(!card.active || (!card.claimed && !kilons_sound_is_mixer(request)))return -K_EIO;
    ac97_poll();
    if(request==SNDCTL_DSP_RESET) {
        if(!reset_channel())return -K_EIO;
        card.running=card.failed=false;card.head=card.tail=card.count=card.partial_count=0;return 0;
    }
    if(request==SNDCTL_DSP_SYNC) {
        int rc=post();if(rc<0)return rc;
        return card.running || card.partial_count?-K_EAGAIN:0;
    }
    if(request==SNDCTL_DSP_POST)return post();
    if(!kilons_sound_ioctl_kind(request))return -K_ENOTTY;
    if(!arg)return -K_EFAULT;
    int *value=arg;
    switch(request) {
    case SOUND_MIXER_READ_DEVMASK:case SOUND_MIXER_READ_STEREODEVS:
        *value=SOUND_MASK_VOLUME|SOUND_MASK_PCM|SOUND_MASK_RECLEV;return 0;
    case SOUND_MIXER_READ_RECMASK:*value=SOUND_MASK_MIC|SOUND_MASK_LINE;return 0;
    case SOUND_MIXER_READ_RECSRC:*value=record_source;return 0;
    case SOUND_MIXER_READ_RECLEV:*value=record_gain;return 0;
    case SOUND_MIXER_READ_CAPS:*value=0;return 0;
    case SOUND_MIXER_READ_VOLUME:*value=card.volume;return 0;
    case SOUND_MIXER_READ_PCM:*value=card.pcm;return 0;
    case SOUND_MIXER_WRITE_VOLUME:*value=card.volume=volume_set(0x02,*value);return 0;
    case SOUND_MIXER_WRITE_PCM:*value=card.pcm=volume_set(0x18,*value);return 0;
    case SOUND_MIXER_WRITE_RECSRC: {
        int source=*value;
        if(source!=SOUND_MASK_MIC && source!=SOUND_MASK_LINE)return -K_EINVAL;
        unsigned select=source==SOUND_MASK_MIC?0U:4U;
        write16(card.mixer+0x1a,(uint16_t)(select|(select<<8)));
        *value=record_source=source;return 0;
    }
    case SOUND_MIXER_WRITE_RECLEV: {
        unsigned l=(unsigned)*value&255U,r=((unsigned)*value>>8)&255U;
        if(l>100)l=100;
        if(r>100)r=100;
        write16(card.mixer+0x1c,(uint16_t)((!l && !r?0x8000U:0U)|
            (((l*15+50)/100)<<8)|((r*15+50)/100)));
        *value=record_gain=(int)(l|(r<<8));return 0;
    }
    case SNDCTL_DSP_GETFMTS:*value=AFMT_S16_LE;return 0;
    case SNDCTL_DSP_GETCAPS:*value=0;return 0;
    case SNDCTL_DSP_GETBLKSIZE:*value=BUFFER_BYTES;return 0;
    case SNDCTL_DSP_GETOSPACE:{
        audio_buf_info *info=arg;
        unsigned free=BUFFERS-card.count;
        *info=(audio_buf_info){(int)free,BUFFERS,BUFFER_BYTES,
                             (int)(free*BUFFER_BYTES-card.partial_count)};
        return 0;
    }
    case SNDCTL_DSP_GETISPACE:return -K_ENOTTY;
    default:break;
    }
    int supported=request==SNDCTL_DSP_SPEED?48000:request==SNDCTL_DSP_CHANNELS?2:
                  request==SNDCTL_DSP_STEREO?1:AFMT_S16_LE;
    /* OSS returns the actual configured value for unsupported requests. */
    *value=supported;return 0;
}

/* Each PCI controller owns independent playback and capture DMA rings.
 * All entry points are serialized by the kernel lock. */
bool ac97_init(void) {
    if(unit_count)return true;
    for(size_t i=0;i<pci_device_count() && unit_count<AC97_MAX_DEVICES;i++) {
        const struct pci_device *dev=pci_device_at(i);
        if(!dev || dev->vendor_id!=0x8086 || dev->device_id!=0x2415 || dev->class_code!=4)continue;
        selected=&units[unit_count];
        if(attach(dev))unit_count++;
        else *selected=(struct audio_unit){0};
    }
    selected=&units[0];return unit_count!=0;
}
unsigned ac97_device_count(void) {return unit_count;}
void ac97_poll_all(void) {
    struct audio_unit *saved=selected;
    for(unsigned i=0;i<unit_count;i++){selected=&units[i];ac97_poll();}
    selected=saved;
}
#define SELECT_UNIT(index,fail)     if((index)>=unit_count)return (fail);     struct audio_unit *saved=selected;selected=&units[index]
#define RESTORE_UNIT(value) do {selected=saved;return (value);} while(0)
bool ac97_claim_at(unsigned i) {SELECT_UNIT(i,false);bool r=ac97_claim();RESTORE_UNIT(r);}
bool ac97_capture_claim_at(unsigned i) {SELECT_UNIT(i,false);bool r=ac97_capture_claim();RESTORE_UNIT(r);}
void ac97_release_at(unsigned i) {
    if(i>=unit_count)return;
    struct audio_unit *saved=selected;selected=&units[i];ac97_release();selected=saved;
}
void ac97_capture_release_at(unsigned i) {
    if(i>=unit_count)return;
    struct audio_unit *saved=selected;selected=&units[i];ac97_capture_release();selected=saved;
}
bool ac97_capture_ready_at(unsigned i) {SELECT_UNIT(i,false);bool r=ac97_capture_ready();RESTORE_UNIT(r);}
bool ac97_writable_at(unsigned i) {SELECT_UNIT(i,false);bool r=ac97_writable();RESTORE_UNIT(r);}
int ac97_read_at(unsigned i,void *p,size_t n) {SELECT_UNIT(i,-K_ENXIO);int r=ac97_capture_read(p,n);RESTORE_UNIT(r);}
int ac97_write_at(unsigned i,const void *p,size_t n) {SELECT_UNIT(i,-K_ENXIO);int r=ac97_write(p,n);RESTORE_UNIT(r);}
int ac97_control_at(unsigned i,unsigned long req,void *p,bool input) {
    SELECT_UNIT(i,-K_ENXIO);
    int r=input?ac97_capture_control(req,p):ac97_control(req,p);RESTORE_UNIT(r);
}
