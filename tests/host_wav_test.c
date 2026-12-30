#include "../system/audio/wav.h"
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
struct stream {unsigned char input[128],output[512];size_t in,pos,out,chunk;int fail;};
static void word(unsigned char *p,unsigned n){p[0]=n;p[1]=n>>8;}
static void dword(unsigned char *p,unsigned n){word(p,n);word(p+2,n>>16);}
static long read_part(void *ctx,void *p,size_t n){
    struct stream *s=ctx;if(n>s->chunk)n=s->chunk;if(n>s->in-s->pos)n=s->in-s->pos;
    memcpy(p,s->input+s->pos,n);s->pos+=n;return (long)n;
}
static int write_part(void *ctx,const unsigned char *p,size_t n){
    struct stream *s=ctx;if(s->fail || n>sizeof s->output-s->out)return -1;
    memcpy(s->output+s->out,p,n);s->out+=n;return 0;
}
static struct stream fixture(unsigned rate,unsigned bits,unsigned channels,unsigned frames) {
    struct stream s={.chunk=3};unsigned char *b=s.input;unsigned block=channels*bits/8,n=frames*block;
    memcpy(b,"RIFF",4);dword(b+4,36+n+(n&1));memcpy(b+8,"WAVEfmt ",8);dword(b+16,16);
    word(b+20,1);word(b+22,channels);dword(b+24,rate);dword(b+28,rate*block);
    word(b+32,block);word(b+34,bits);memcpy(b+36,"data",4);dword(b+40,n);
    for(unsigned i=0;i<frames;i++)for(unsigned c=0;c<channels;c++) {
        unsigned char *p=b+44+i*block+c*(bits/8);
        if(bits==8)*p=(unsigned char)(128+i*32);
        else word(p,(unsigned)(i*1000+c*100));
    }
    s.in=44+n+(n&1);return s;
}
static struct stream extensible(unsigned bits,unsigned channels) {
    struct stream s=fixture(48000,bits,channels,2);
    unsigned char *b=s.input;
    size_t data=s.in-44;
    memmove(b+68,b+44,data);
    dword(b+16,40);word(b+20,0xfffe);word(b+36,22);word(b+38,bits);
    dword(b+40,channels==2?3:4);
    static const unsigned char guid[16]={1,0,0,0,0,0,0x10,0,0x80,0,0,0xaa,0,0x38,0x9b,0x71};
    memcpy(b+44,guid,16);
    memcpy(b+60,"data",4);dword(b+64,(unsigned)data);
    dword(b+4,60+(unsigned)data);
    s.in=68+data;
    return s;
}
static void wide_samples(struct stream *s,size_t start,unsigned bits,unsigned channels) {
    static const int values[4]={-32768,32767,-1234,2345};
    for(unsigned i=0;i<2;i++)for(unsigned c=0;c<channels;c++) {
        unsigned char *p=s->input+start+(i*channels+c)*(bits/8);
        unsigned value=(unsigned)(uint16_t)values[i*2+c];
        for(unsigned j=0;j<bits/8-2;j++)p[j]=0x5a;
        word(p+bits/8-2,value);
    }
}
static int output_word(const struct stream *s,size_t i) {
    unsigned v=s->output[i]|(unsigned)s->output[i+1]<<8;
    return v&0x8000?(int)v-65536:(int)v;
}
int main(void){
    unsigned char header[44];
    assert(!wav_pcm16_header(header,192000));
    assert(!memcmp(header,"RIFF",4) && !memcmp(header+36,"data",4));
    assert(header[24]==0x80 && header[25]==0xbb && header[22]==2 && header[34]==16);
    assert(wav_pcm16_header(header,3)<0 && wav_pcm16_header(header,UINT32_MAX)<0);
    assert(wav_pcm16_header(NULL,0)<0);
    struct stream s=fixture(48000,16,2,3);
    assert(!wav_play(read_part,&s,write_part,&s) && s.out==12);
    assert(!memcmp(s.output,s.input+44,12));
    s=fixture(24000,8,1,2);
    assert(!wav_play(read_part,&s,write_part,&s) && s.out==16);
    assert(s.output[0]==0 && s.output[1]==0 && s.output[4]==0 && s.output[5]==0x10);
    s=fixture(96000,16,1,4);
    assert(!wav_play(read_part,&s,write_part,&s) && s.out==8);
    s=fixture(48000,16,1,2);s.input[20]=3;assert(wav_play(read_part,&s,write_part,&s)<0);
    s=fixture(48000,16,1,2);s.in--;assert(wav_play(read_part,&s,write_part,&s)<0);
    s=fixture(48000,8,1,3);
    assert(!wav_play(read_part,&s,write_part,&s) && s.out==12);
    s=fixture(48000,8,1,3);s.in--;
    assert(wav_play(read_part,&s,write_part,&s)<0);
    s=fixture(48000,16,1,2);s.fail=1;assert(wav_play(read_part,&s,write_part,&s)<0);
    for(unsigned bits=24;bits<=32;bits+=8) {
        s=fixture(48000,bits,2,2);wide_samples(&s,44,bits,2);
        assert(!wav_play(read_part,&s,write_part,&s) && s.out==8);
        assert(output_word(&s,0)==-32768 && output_word(&s,2)==32767);
        assert(output_word(&s,4)==-1234 && output_word(&s,6)==2345);
        s=extensible(bits,2);wide_samples(&s,68,bits,2);
        assert(!wav_play(read_part,&s,write_part,&s) && s.out==8);
        assert(output_word(&s,0)==-32768 && output_word(&s,6)==2345);
    }
    s=extensible(24,1);word(s.input+38,20);
    assert(!wav_play(read_part,&s,write_part,&s) && s.out==8);
    s=extensible(24,2);s.input[44]=3;assert(wav_play(read_part,&s,write_part,&s)<0);
    s=extensible(24,2);dword(s.input+40,12);assert(wav_play(read_part,&s,write_part,&s)<0);
    s=extensible(24,2);word(s.input+38,25);assert(wav_play(read_part,&s,write_part,&s)<0);
    s=extensible(24,2);word(s.input+36,23);assert(wav_play(read_part,&s,write_part,&s)<0);
    s=extensible(24,2);s.in=42;assert(wav_play(read_part,&s,write_part,&s)<0);
    assert(wav_play(NULL,NULL,write_part,&s)<0 && wav_play(read_part,&s,NULL,NULL)<0);
    puts("WAV parsing, short reads, resampling, truncation and errors PASS");
}
