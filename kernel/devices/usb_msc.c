#include <kilons/usb_msc.h>
#include <kilons/block.h>
#include <kilons/kerrno.h>

/* Bulk-Only Transport uses little-endian wrappers around big-endian SCSI
 * commands. The block layer adapts native 512-byte and 4096-byte sectors. */
#define CBW_SIG UINT32_C(0x43425355)
#define CSW_SIG UINT32_C(0x53425355)
static void le32(uint8_t *p,uint32_t v) {
    for(unsigned i=0;i<4;i++)p[i]=(uint8_t)(v>>(8*i));
}
static uint32_t getle(const uint8_t *p) {
    return (uint32_t)p[0]|(uint32_t)p[1]<<8|(uint32_t)p[2]<<16|(uint32_t)p[3]<<24;
}
static uint32_t be32(const uint8_t *p) {
    return (uint32_t)p[3]|(uint32_t)p[2]<<8|(uint32_t)p[1]<<16|(uint32_t)p[0]<<24;
}
static uint64_t be64(const uint8_t *p) {return (uint64_t)be32(p)<<32|be32(p+4);}
static void putbe(uint8_t *p,uint64_t v,unsigned n) {
    while(n){p[--n]=(uint8_t)v;v>>=8;}
}
int usb_msc_parse(const uint8_t *p,size_t n,struct usb_msc_interface *out) {
    if(!p || !out || n<9 || p[0]<9 || p[1]!=2)return -K_EINVAL;
    size_t total=p[2]|(size_t)p[3]<<8;
    if(total>n || total<p[0])return -K_EINVAL;
    struct usb_msc_interface candidate={0},found={0};
    bool selected=false;
    for(size_t pos=0;pos<total;) {
        if(total-pos<2 || p[pos]<2 || p[pos]>total-pos)return -K_EINVAL;
        const uint8_t *d=p+pos;
        if(d[1]==4) {
            if(d[0]<9)return -K_EINVAL;
            if(!found.in && selected && candidate.in && candidate.out)found=candidate;
            selected=d[3]==0 && d[5]==8 && d[6]==6 && d[7]==0x50;
            candidate=(struct usb_msc_interface){.number=d[2]};
        } else if(d[1]==5 && selected) {
            if(d[0]<7)return -K_EINVAL;
            if((d[3]&3)==2 && (d[2]&15) && !(d[2]&0x70)) {
                if(d[2]&0x80)candidate.in=d[2];else candidate.out=d[2];
            }
        }
        pos+=d[0];
    }
    if(!found.in && selected && candidate.in && candidate.out)found=candidate;
    if(found.in){*out=found;return 1;}
    return 0;
}
static void reset(struct usb_msc *m) {
    size_t actual;
    struct usb_setup_packet s={0x21,0xff,0,m->interface.number,0};
    (void)usb_hcd_control(m->device,&s,NULL,0,&actual,1000);
    s=(struct usb_setup_packet){0x02,1,0,m->interface.in,0};
    (void)usb_hcd_control(m->device,&s,NULL,0,&actual,1000);
    s.index=m->interface.out;
    (void)usb_hcd_control(m->device,&s,NULL,0,&actual,1000);
}
static bool command(struct usb_msc *m,const uint8_t *cdb,unsigned size,
                    void *data,unsigned bytes,bool in) {
    if(!m || !m->online || !size || size>16 || bytes>4096 || (bytes && !data))return false;
    uint8_t cbw[31]={0},csw[13];size_t actual=0;
    uint32_t tag=++m->tag;if(!tag)tag=++m->tag;
    le32(cbw,CBW_SIG);le32(cbw+4,tag);le32(cbw+8,bytes);
    cbw[12]=in?0x80:0;cbw[14]=(uint8_t)size;
    for(unsigned i=0;i<size;i++)cbw[15+i]=cdb[i];
    if(usb_hcd_bulk(m->device,m->interface.out,cbw,sizeof cbw,&actual,5000)<0 ||
       actual!=sizeof cbw)goto bad;
    if(bytes && (usb_hcd_bulk(m->device,in?m->interface.in:m->interface.out,
                              data,bytes,&actual,10000)<0 || actual!=bytes))goto bad;
    if(usb_hcd_bulk(m->device,m->interface.in,csw,sizeof csw,&actual,5000)<0 ||
       actual!=sizeof csw || getle(csw)!=CSW_SIG || getle(csw+4)!=tag ||
       getle(csw+8)!=0 || csw[12]>1)goto bad;
    return csw[12]==0;
bad:
    reset(m);return false;
}
static bool sector(struct usb_msc *m,uint64_t lba,void *data,bool write) {
    uint8_t cdb[16]={0};unsigned size;
    if(lba<=UINT32_MAX) {
        cdb[0]=write?0x2a:0x28;putbe(cdb+2,lba,4);cdb[8]=1;size=10;
    } else {
        cdb[0]=write?0x8a:0x88;putbe(cdb+2,lba,8);cdb[13]=1;size=16;
    }
    return command(m,cdb,size,data,m->sector_size,!write);
}
static bool read_sector(void *ctx,uint64_t lba,void *out) {
    struct usb_msc *m=ctx;
    if(__atomic_exchange_n(&m->busy,1,__ATOMIC_ACQUIRE))return false;
    bool ok=sector(m,lba,out,false);
    __atomic_store_n(&m->busy,0,__ATOMIC_RELEASE);
    return ok;
}
static bool write_sector(void *ctx,uint64_t lba,const void *in) {
    struct usb_msc *m=ctx;
    if(!m->writable || __atomic_exchange_n(&m->busy,1,__ATOMIC_ACQUIRE))return false;
    bool ok=sector(m,lba,(void *)in,true);
    __atomic_store_n(&m->busy,0,__ATOMIC_RELEASE);
    return ok;
}
static bool flush(void *ctx) {
    struct usb_msc *m=ctx;
    if(__atomic_exchange_n(&m->busy,1,__ATOMIC_ACQUIRE))return false;
    uint8_t cdb[10]={0x35};
    bool ok=command(m,cdb,sizeof cdb,NULL,0,false);
    __atomic_store_n(&m->busy,0,__ATOMIC_RELEASE);
    return ok;
}
/* A newly connected disk can report UNIT ATTENTION or NOT READY on the
 * first command. Fetch sense data and retry only these conditions. */
static bool ready(struct usb_msc *m) {
    uint8_t test[6]={0},request[6]={0x03,0,0,0,18,0},sense[18];
    for(unsigned attempt=0;attempt<4;attempt++) {
        if(command(m,test,6,NULL,0,false))return true;
        if(!command(m,request,6,sense,sizeof sense,true))return false;
        unsigned response=sense[0]&0x7f;
        unsigned key=response==0x70 || response==0x71?sense[2]&15:
                     response==0x72 || response==0x73?sense[1]&15:0;
        if(key!=2 && key!=6)return false;
    }
    return false;
}
int usb_msc_attach(struct usb_msc *m,struct usb_hcd_device *device,
                   const struct usb_msc_interface *iface) {
    if(!m || !device || !iface || !(iface->in&0x80) || (iface->out&0x80))return -K_EINVAL;
    *m=(struct usb_msc){.device=device,.interface=*iface,.disk=-1,.online=true};
    uint8_t capacity[32]={0},readcap[16]={0x25};
    if(!ready(m) || !command(m,readcap,10,capacity,8,true))goto fail;
    uint64_t last=be32(capacity);uint32_t bytes=be32(capacity+4);
    if(last==UINT32_MAX) {
        readcap[0]=0x9e;readcap[1]=0x10;readcap[13]=32;
        if(!command(m,readcap,16,capacity,32,true))goto fail;
        last=be64(capacity);bytes=be32(capacity+8);
    }
    if((bytes!=512 && bytes!=4096) || last==UINT64_MAX)goto fail;
    m->sector_size=bytes;
    /* MODE SENSE(6) write-protect bit and successful cache sync are both
     * required before exposing writes. Unknown capabilities remain read-only. */
    uint8_t mode[4]={0},sense[6]={0x1a,0x08,0x3f,0,4,0};
    m->writable=command(m,sense,6,mode,4,true) && !(mode[2]&0x80) && flush(m);
    struct block_native_device dev={last+1,bytes,read_sector,m->writable?write_sector:NULL,m};
    m->disk=block_register_native(&dev);
    if(m->disk<0)goto fail;
    if(m->writable)(void)block_set_flush(m->disk,flush,m);
    (void)block_scan_partitions(m->disk);
    return m->disk;
fail:
    m->online=false;return -K_EIO;
}
void usb_msc_detach(struct usb_msc *m) {
    if(!m || !m->online)return;
    if(m->disk>=0)(void)block_set_offline(m->disk);
    m->online=false;m->writable=false;
}
