#include <kilons/ac97.h>
#include <kilons/pci.h>
#include <kilons/memory.h>
#include <kilons/kerrno.h>
#include "../include/sys/soundcard.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdint.h>

static unsigned char pages[128][4096] __attribute__((aligned(4096)));
static unsigned allocated,freed,fail_after=99;
static uint8_t civ,lvi,cr;
static uint16_t sr;
static uint8_t input_civ,input_cr,input_lvi;
static uint16_t input_sr;
static uint32_t input_bdbar;
static uint32_t bdbar,global=2;
static unsigned mixer_writes;
static struct pci_device dev={.vendor_id=0x8086,.device_id=0x2415,.class_code=4};
size_t pci_device_count(void){return 1;}
const struct pci_device *pci_device_at(size_t i){return i?NULL:&dev;}
struct pci_bar pci_get_bar(const struct pci_device *d,unsigned i){
    (void)d;return (struct pci_bar){PCI_BAR_IO,i==0?0x1000:0x2000,false};
}
static uint16_t pci_command;
static bool reject_master, codec_missing;
uint16_t pci_read16(struct pci_address a,uint16_t off){(void)a;assert(off==4);return pci_command;}
void pci_write16(struct pci_address a,uint16_t off,uint16_t value){(void)a;assert(off==4);pci_command=value;}
bool pci_update_command(struct pci_address a,uint16_t clear,uint16_t set) {
    (void)a;
    if(reject_master && (set&PCI_COMMAND_BUS_MASTER))return false;
    pci_command=(uint16_t)((pci_command&~clear)|set);return true;
}
bool pci_enable(const struct pci_device *d,uint16_t bits){return pci_update_command(d->address,0,bits);}
uint64_t page_alloc(void){return allocated>=fail_after?0:(uint64_t)(++allocated)*4096;}
uint64_t page_alloc_below(uint64_t ceiling) {
    uint64_t p=page_alloc();
    if(p && p>=ceiling){(void)page_free(p);return 0;}
    return p;
}
bool page_free(uint64_t p){assert(p && p%4096==0);freed++;return true;}
void *memory_phys_ptr(uint64_t p){return p && p/4096<=128?pages[p/4096-1]:NULL;}
uint8_t ac97_test_in8(uint16_t p){
    if(p==0x2014)return civ;
    if(p==0x201b)return cr;
    if(p==0x2004)return input_civ;
    if(p==0x200b)return input_cr;
    assert(0);return 0;
}
uint16_t ac97_test_in16(uint16_t p){if(p==0x2006)return input_sr;assert(p==0x2016);return sr;}
uint32_t ac97_test_in32(uint16_t p){if(p==0x202c)return global;assert(p==0x2030);return codec_missing?UINT32_MAX:0x100;}
void ac97_test_out8(uint16_t p,uint8_t v){
    if(p==0x200b){input_cr=0;if(v==2){input_civ=0;input_sr=1;}if(v==1){input_cr=1;input_sr=0;}return;}
    if(p==0x2005){input_lvi=v;if(input_cr==1 && (input_sr&1)){input_civ=(input_civ+1)%32;input_sr=0;}return;}
    if(p==0x201b){cr=0;if(v==2){civ=0;sr=1;}if(v==1){cr=1;sr=0;}return;}
    assert(p==0x2015);lvi=v;
    if(cr==1 && (sr&1)){civ=(uint8_t)((civ+1)%32);sr=0;}
}
void ac97_test_out16(uint16_t p,uint16_t v){
    if(p==0x2006){input_sr&=(uint16_t)~v;return;}
    if(p==0x2016){sr&=(uint16_t)~v;return;}
    assert(p==0x1000 || p==0x1002 || p==0x1018 || p==0x101a || p==0x101c);mixer_writes++;
}
void ac97_test_out32(uint16_t p,uint32_t v){
    if(p==0x202c){global=v;return;}
    if(p==0x2000){input_bdbar=v;return;}
    assert(p==0x2010);bdbar=v;
}
static void complete_capture(void) {
    assert(input_cr==1 && !(input_sr&1));
    struct desc {uint32_t addr;uint16_t samples,flags;};
    struct desc *list=(struct desc *)pages[input_bdbar/4096-1];
    assert(list[input_civ].samples==2048 && !(list[input_civ].addr%4096));
    memset(pages[list[input_civ].addr/4096-1],input_civ,4096);
    if(input_civ==input_lvi)input_sr=5;
    else {input_civ=(input_civ+1)%32;input_sr=8;}
}
int main(void){
    pci_command=PCI_COMMAND_BUS_MASTER;codec_missing=true;
    assert(!ac97_init() && !allocated && !(pci_command&PCI_COMMAND_BUS_MASTER));
    codec_missing=false;reject_master=true;
    assert(!ac97_init() && allocated==9 && freed==9 && !(pci_command&PCI_COMMAND_BUS_MASTER));
    allocated=freed=mixer_writes=0;reject_master=false;
    fail_after=3;assert(!ac97_init() && allocated==3 && freed==3 && !(pci_command&4));
    allocated=freed=0;fail_after=99;
    assert(ac97_init() && allocated==9 && mixer_writes==10 && (pci_command&5)==5);
    int value=0;
    assert(ac97_control(SOUND_MIXER_READ_DEVMASK,&value)==0 &&
           value==(SOUND_MASK_VOLUME|SOUND_MASK_PCM|SOUND_MASK_RECLEV));
    value=140|(25<<8);
    assert(ac97_control(SOUND_MIXER_WRITE_VOLUME,&value)==0 && value==(100|(25<<8)));
    value=0;
    assert(ac97_control(SOUND_MIXER_READ_VOLUME,&value)==0 && value==(100|(25<<8)));
    assert(ac97_control(SNDCTL_DSP_GETFMTS,&value)==-K_EIO);
    assert(ac97_claim() && !ac97_claim() && ac97_writable());
    unsigned char pcm[4096]={1,2,3,4};
    assert(ac97_write(pcm,3)==3 && !bdbar);
    assert(ac97_write(pcm+3,1)==1 && bdbar==4096 && lvi==0);
    assert(!memcmp(pages[1],pcm,4));
    assert(ac97_control(SNDCTL_DSP_SYNC,NULL)==-K_EAGAIN);
    for(int i=1;i<8;i++)assert(ac97_write(pcm,sizeof pcm)==sizeof pcm);
    assert(!ac97_writable() && ac97_write(pcm,4)==-K_EAGAIN);
    civ=3;sr=8;ac97_poll();assert(ac97_writable());
    assert(ac97_write(pcm,4)==4 && lvi==8);
    civ=8;sr=5;ac97_poll();assert(ac97_control(SNDCTL_DSP_SYNC,NULL)==0);
    audio_buf_info space;
    assert(ac97_control(SNDCTL_DSP_GETOSPACE,&space)==0 && space.fragments==8 && space.bytes==32768);
    assert(ac97_control(SNDCTL_DSP_GETFMTS,&value)==0 && value==AFMT_S16_LE);
    assert(ac97_control(SNDCTL_DSP_GETBLKSIZE,&value)==0 && value==4096);
    value=123;assert(ac97_control(SNDCTL_DSP_SPEED,&value)==0 && value==48000);
    assert(ac97_control(SNDCTL_DSP_CHANNELS,&value)==0 && value==2);
    assert(ac97_control(SNDCTL_DSP_SETFMT,&value)==0 && value==AFMT_S16_LE);
    assert(ac97_write(pcm,1)==1 && ac97_control(SNDCTL_DSP_SYNC,NULL)==-K_EAGAIN);
    sr=16;ac97_poll();assert(ac97_write(pcm,4)==-K_EIO);
    assert(ac97_control(SNDCTL_DSP_RESET,NULL)==0 && ac97_writable());
    assert(ac97_write(pcm,1)==1 && ac97_control(SNDCTL_DSP_POST,NULL)==0);
    assert(ac97_control(SNDCTL_DSP_GETOSPACE,&space)==0 && space.fragments==7);
    ac97_release();assert(!ac97_claim());
    civ=0;sr=5;ac97_poll();
    assert(ac97_claim());ac97_release();
    value=SOUND_MASK_LINE;
    assert(ac97_control(SOUND_MIXER_WRITE_RECSRC,&value)==0 && value==SOUND_MASK_LINE);
    value=SOUND_MASK_LINE|SOUND_MASK_MIC;
    assert(ac97_control(SOUND_MIXER_WRITE_RECSRC,&value)==-K_EINVAL);
    value=140|(15<<8);
    assert(ac97_control(SOUND_MIXER_WRITE_RECLEV,&value)==0 && value==(100|(15<<8)));
    unsigned baseline=freed;
    fail_after=allocated+3;
    assert(!ac97_capture_claim() && freed==baseline+3);
    fail_after=32;
    assert(ac97_capture_claim() && !ac97_capture_claim() && input_bdbar && input_lvi==7);
    assert(!ac97_capture_ready() && ac97_capture_read(pcm,4)==-K_EAGAIN);
    unsigned first=(unsigned)(input_bdbar/4096);
    assert(first+8<=128);
    memset(pages[first],0x42,4096); /* first data page follows descriptor page */
    input_civ=2;input_sr=8;
    assert(ac97_capture_ready());
    assert(ac97_capture_control(SNDCTL_DSP_GETISPACE,&space)==0 && space.bytes==8192);
    assert(ac97_capture_read(pcm,17)==17 && pcm[0]==0x42 && pcm[16]==0x42);
    assert(ac97_capture_control(SNDCTL_DSP_GETISPACE,&space)==0 && space.bytes==8192-17);
    assert(ac97_capture_read(pcm,4096)==4096 && input_lvi==8);
    input_sr=5;input_civ=7;
    assert(ac97_capture_ready());
    while(ac97_capture_read(pcm,sizeof pcm)>0) {
        /* Stop after draining the completed batch. */
        if(input_lvi==15)break;
    }
    input_sr=16;
    assert(ac97_capture_read(pcm,4)==-K_EIO);
    assert(ac97_capture_control(SNDCTL_DSP_RESET,NULL)==0);
    ac97_capture_release();assert(!ac97_capture_ready());
    /* Wrap the hardware list repeatedly, including a full halt and resume.
     * Every returned fragment must belong to the expected descriptor. */
    fail_after=99;
    assert(ac97_capture_claim());
    unsigned expected=0;
    for(unsigned batch=0;batch<12;batch++) {
        for(unsigned i=0;i<8;i++)complete_capture();
        assert(ac97_capture_ready());
        for(unsigned i=0;i<8;i++) {
            assert(ac97_capture_read(pcm,sizeof pcm)==sizeof pcm);
            for(unsigned j=0;j<sizeof pcm;j++)assert(pcm[j]==(unsigned char)(expected%32));
            expected++;
        }
    }
    ac97_capture_release();
    puts("AC97 playback/capture DMA, mixer, drain and error recovery PASS");
}
