#include <kilons/usb_msc.h>
#include <kilons/block.h>
#include <assert.h>
#include <stdio.h>
#include <string.h>

static unsigned char sectors[64][4096],cbw[31];
static int phase,broken,resets,readonly,attention,command_failed,large,read16,native4k;
static unsigned le(const unsigned char *p) {
    return p[0]|(unsigned)p[1]<<8|(unsigned)p[2]<<16|(unsigned)p[3]<<24;
}
static void putle(unsigned char *p,unsigned v) {
    for(unsigned i=0;i<4;i++)p[i]=(unsigned char)(v>>(i*8));
}
int usb_hcd_control(struct usb_hcd_device *d,const struct usb_setup_packet *s,
                    void *buf,size_t n,size_t *actual,uint32_t timeout) {
    (void)d;(void)buf;(void)n;(void)timeout;
    if(s->request==0xff){resets++;phase=0;}
    *actual=0;return 0;
}
int usb_hcd_bulk(struct usb_hcd_device *d,uint8_t ep,void *buf,size_t n,
                 size_t *actual,uint32_t timeout) {
    (void)d;(void)timeout;*actual=n;
    if(phase==0) {
        assert(ep==2 && n==31);memcpy(cbw,buf,n);
        assert(le(cbw)==0x43425355U);
        command_failed=0;
        if(cbw[15]==0 && attention){attention--;command_failed=1;}
        phase=le(cbw+8)?1:2;
    } else if(phase==1) {
        assert(n==le(cbw+8));
        unsigned char *c=cbw+15,*b=buf;
        assert(ep==((cbw[12]&0x80)?0x81:2));
        if(cbw[12]&0x80)memset(b,0,n);
        if(c[0]==0x25){
            if(large){memset(b,0xff,4);}else b[3]=63;
            b[6]=native4k?0x10:2;
        }
        else if(c[0]==0x9e){
            assert(large && c[1]==0x10 && n==32);
            b[3]=1;b[7]=16;b[10]=2;
        }
        else if(c[0]==0x03){assert(n==18);b[0]=0x70;b[2]=6;}
        else if(c[0]==0x88){
            assert(large && n==512 && c[5]==1 && c[13]==1);
            memset(b,0x73,n);read16++;
        }
        else if(c[0]==0x1a)b[2]=readonly?0x80:0;
        else {
            unsigned lba=(unsigned)c[2]<<24|(unsigned)c[3]<<16|(unsigned)c[4]<<8|c[5];
            assert(lba<64 && n==(native4k?4096U:512U));
            if(c[0]==0x28)memcpy(b,sectors[lba],n);
            else if(c[0]==0x2a)memcpy(sectors[lba],b,n);
            else assert(0);
        }
        phase=2;
    } else {
        assert(ep==0x81 && n==13);
        unsigned char *p=buf;memset(p,0,n);putle(p,0x53425355U);
        putle(p+4,le(cbw+4)+(broken?1:0));p[12]=(unsigned char)command_failed;phase=0;
    }
    return 0;
}
int main(void) {
    static const unsigned char config[]={
        9,2,32,0,1,1,0,0x80,50,9,4,0,0,2,8,6,0x50,0,
        7,5,0x81,2,64,0,0,7,5,2,2,64,0,0};
    struct usb_msc_interface iface;
    assert(usb_msc_parse(config,sizeof config,&iface)==1 && iface.in==0x81 && iface.out==2);
    assert(usb_msc_parse(config,sizeof config-1,&iface)<0);
    unsigned char malformed[sizeof config];memcpy(malformed,config,sizeof config);
    malformed[18]=1;assert(usb_msc_parse(malformed,sizeof malformed,&iface)<0);
    block_init();
    sectors[0][510]=0x55;sectors[0][511]=0xaa;
    sectors[0][450]=0x83;sectors[0][454]=4;sectors[0][458]=20;
    struct usb_msc m;
    struct usb_hcd_device *dev=(struct usb_hcd_device *)(uintptr_t)1;
    int disk=usb_msc_attach(&m,dev,&iface);assert(disk>=0 && m.writable);
    int part=block_partition_id(disk,1);assert(part>=0);
    unsigned char data[512],out[512];memset(data,0x5a,sizeof data);
    assert(block_write(disk,5,data) && block_read(disk,5,out) && !memcmp(data,out,512));
    assert(block_flush(disk));
    broken=1;assert(!block_read(disk,5,out) && resets==1);broken=0;
    usb_msc_detach(&m);
    assert(!block_read(disk,5,out) && !block_write(disk,5,data) && !block_flush(disk));
    uint64_t n;bool w;assert(!block_info(disk,&n,&w) && !block_info(part,&n,&w));
    assert(!block_read(part,0,out));
    readonly=1;struct usb_msc next;
    int second=usb_msc_attach(&next,dev,&iface);
    assert(second>disk && !next.writable && block_read(second,5,out) && !block_write(second,5,data));
    usb_msc_detach(&next);
    readonly=0;large=1;attention=1;
    struct usb_msc big;
    int bigdisk=usb_msc_attach(&big,dev,&iface);
    assert(bigdisk>=0 && big.writable && attention==0);
    assert(block_info(bigdisk,&n,&w) && n==UINT64_C(0x100000011));
    int previous=read16;
    assert(block_read(bigdisk,UINT64_C(0x100000000),out) && out[0]==0x73 && read16==previous+1);
    usb_msc_detach(&big);
    large=0;native4k=1;
    struct usb_msc fourk;
    int fourkdisk=usb_msc_attach(&fourk,dev,&iface);
    assert(fourkdisk>=0 && fourk.writable && block_native_sector_size(fourkdisk)==4096);
    memset(sectors[5],0xa6,4096);memset(data,0x39,sizeof data);
    /* A logical 512-byte write must preserve the rest of the native sector. */
    assert(block_write(fourkdisk,42,data) && block_read(fourkdisk,42,out));
    assert(!memcmp(data,out,512));
    for(unsigned i=0;i<4096;i++)assert(sectors[5][i]==(i>=1024 && i<1536?0x39:0xa6));
    assert(block_flush(fourkdisk));usb_msc_detach(&fourk);
    puts("USB BOT / SCSI capacity / read-write / flush / removal PASS");
}
