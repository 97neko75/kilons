#include "common.h"
#include "../../vendor/zlib-inflate/zlib.h"
/* Fixed-Huffman DEFLATE with a bounded, per-block LZ77 dictionary.
 * Decoding uses zlib's streaming inflater, including gzip CRC verification. */
struct bits {int fd,err;unsigned hold,n;unsigned char buf[8192];size_t used;};
static void byte(struct bits *b,unsigned v)
{
    if(b->err)return;
    b->buf[b->used++]=(unsigned char)v;
    if(b->used==sizeof b->buf){if(send_bytes(b->fd,b->buf,b->used)<0)b->err=1;b->used=0;}
}
static void putbits(struct bits *b,unsigned value,unsigned n)
{
    b->hold|=value<<b->n;b->n+=n;
    while(b->n>=8){byte(b,b->hold);b->hold>>=8;b->n-=8;}
}
static unsigned reverse(unsigned x,unsigned n)
{unsigned r=0;while(n--){r=(r<<1)|(x&1);x>>=1;}return r;
        }
static void literal(struct bits *b,unsigned c)
{
    unsigned code,n;
    if(c<=143){code=0x30+c;n=8;}
    else if(c<=255){code=0x190+c-144;n=9;}
    else if(c<=279){code=c-256;n=7;}
    else {code=0xc0+c-280;n=8;}
    putbits(b,reverse(code,n),n);
}
static const unsigned short lbase[]={3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
static const unsigned char lextra[]={0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
static const unsigned short dbase[]={1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577};
static const unsigned char dextra[]={0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
#define CHUNK 32768
static unsigned char data[CHUNK];
static int head[4096],prev[CHUNK];
static unsigned hash3(const unsigned char *p)
{return ((unsigned)p[0]*251U+(unsigned)p[1]*31U+p[2])&4095U;
        }
static void insert(size_t i,size_t n)
{
    if(i+2>=n)return;
    unsigned h=hash3(data+i);prev[i]=head[h];head[h]=(int)i;
}
static void block(struct bits *b,size_t n)
{
    putbits(b,2,3); /* non-final fixed block */
    for(unsigned i=0;i<4096;i++)head[i]=-1;
    size_t i=0;
    while(i<n){
        unsigned best=0,dist=0;
        if(i+2<n){
            int j=head[hash3(data+i)];
            for(unsigned tries=0;j>=0 && tries<32;tries++,j=prev[j]){
                unsigned len=0;
                while(len<258 && i+len<n && data[(size_t)j+len]==data[i+len])len++;
                if(len>best){best=len;dist=(unsigned)(i-(size_t)j);if(len==258)break;
        }
            }
        }
        if(best>=3){
            unsigned l=0,d=0;
            while(l+1<sizeof lbase/sizeof *lbase && lbase[l+1]<=best)l++;
            literal(b,257+l);putbits(b,best-lbase[l],lextra[l]);
            while(d+1<sizeof dbase/sizeof *dbase && dbase[d+1]<=dist)d++;
            putbits(b,reverse(d,5),5);putbits(b,dist-dbase[d],dextra[d]);
            for(unsigned j=0;j<best;j++)insert(i+j,n);
            i+=best;
        }else {literal(b,data[i]);insert(i,n);i++;}
    }
    literal(b,256);
}
static int compress_fd(int in,int out)
{
    static const unsigned char hdr[]={0x1f,0x8b,8,0,0,0,0,0,0,255};
    struct bits b={.fd=out};for(unsigned i=0;i<sizeof hdr;i++)byte(&b,hdr[i]);
    unsigned long crc=0;uint32_t total=0;
    for(;;){
        ssize_t n=read(in,data,sizeof data);
        if(n<0 && errno==EINTR)continue;
        if(n<0)return -1;
        if(!n)break;
        crc=crc32(crc,data,(unsigned)n);total+=(uint32_t)n;block(&b,(size_t)n);
        if(b.err)return -1;
    }
    putbits(&b,3,3);literal(&b,256);
    if(b.n){byte(&b,b.hold);b.n=b.hold=0;}
    for(unsigned i=0;i<4;i++)byte(&b,(unsigned)(crc>>(8*i)));
    for(unsigned i=0;i<4;i++)byte(&b,total>>(8*i));
    if(!b.err && b.used && send_bytes(out,b.buf,b.used)<0)b.err=1;
    return b.err?-1:0;
}
static voidpf zalloc_k(voidpf opaque,uInt n,uInt size)
{
    (void)opaque;if(size && n>SIZE_MAX/size)return NULL;
    return calloc(n,size);
}
static void zfree_k(voidpf opaque,voidpf p){(void)opaque;free(p);}
static int decompress_fd(int in,int out,int test)
{
    z_stream z={.zalloc=zalloc_k,.zfree=zfree_k};
    if(inflateInit2(&z,31)!=Z_OK){errno=ENOMEM;return -1;
        }
    unsigned char input[8192],output[8192];int result=-1,ended=0,eof=0;
    for(;;){
        if(!z.avail_in && !eof){
            ssize_t n;do{n=read(in,input,sizeof input);}while(n<0 && errno==EINTR);
            if(n<0)break;
            if(!n)eof=1;
            else {z.next_in=input;z.avail_in=(unsigned)n;}
        }
        if(ended){
            if(eof && !z.avail_in){result=0;break;
        }
            if(inflateReset(&z)!=Z_OK)break;
            ended=0;
        }
        z.next_out=output;z.avail_out=sizeof output;
        int rc=inflate(&z,Z_NO_FLUSH);
        size_t n=sizeof output-z.avail_out;
        if(n && !test && send_bytes(out,output,n)<0)break;
        if(rc==Z_STREAM_END){ended=1;continue;
        }
        if(rc!=Z_OK || (eof && !n)){errno=EIO;break;
        }
    }
    inflateEnd(&z);return result;
}
int main(int argc,char **argv)
{
    int c,decode=0,stdout_mode=0,test=0,force=0,failed=0;
    while((c=getopt(argc,argv,"dctf"))!=-1)
        if(c=='d')decode=1;else if(c=='c')stdout_mode=1;else if(c=='t')test=decode=1;
        else if(c=='f')force=1;else return usage("gzip [-dctf] [file ...]");
    int count=argc-optind;
    for(int j=0;j<(count?count:1);j++){
        const char *path=count?argv[optind+j]:"-";
        int in=!strcmp(path,"-")?0:open(path,O_RDONLY);
        if(in<0){failed|=complain(path);continue;
        }
        int out=1,created=0;char dest[PATH_MAX],temporary[PATH_MAX];
        if(!stdout_mode && !test && in!=0){
            size_t n=strlen(path);
            if(n+4>=sizeof dest || (decode && (n<3 || strcmp(path+n-3,".gz")))){
                dprintf(2,"gzip: invalid output name: %s\n",path);close(in);failed=1;continue;
            }
            strcpy(dest,path);
            if(decode)dest[n-3]=0;else strcat(dest,".gz");
            if(force){
                int k=snprintf(temporary,sizeof temporary,"%s.tmp.XXXXXX",dest);
                if(k<0 || (size_t)k>=sizeof temporary){errno=ENAMETOOLONG;out=-1;}
                else out=mkstemp(temporary);
                if(out>=0){
                    struct stat st;
                    if(fstat(in,&st)<0 || fchmod(out,st.st_mode&0777)<0){
                        int e=errno;close(out);unlink(temporary);errno=e;out=-1;
                    }
                }
            }else out=open(dest,O_WRONLY|O_CREAT|O_EXCL,0666);
            if(out<0){failed|=complain(dest);close(in);continue;}
            created=1;
        }
        int rc=decode?decompress_fd(in,out,test):compress_fd(in,out);
        int err=errno;
        if(in!=0 && close(in)<0){rc=-1;err=errno;}
        if(out!=1 && close(out)<0){rc=-1;err=errno;}
        if(!rc && created && force && rename(temporary,dest)<0){rc=-1;err=errno;}
        if(rc<0){if(created)unlink(force?temporary:dest);errno=err;failed|=complain(path);}
        else if(created && unlink(path)<0)failed|=complain(path);
    }
    return failed;
}
