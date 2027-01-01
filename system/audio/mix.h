#ifndef KILONS_AUDIO_MIX_H
#define KILONS_AUDIO_MIX_H
#include <stddef.h>
#include <stdint.h>
#define KA_RATE 48000
#define KA_CHANNELS 2
#define KA_FRAME 4
#define KA_STREAMS 12
#define KA_QUEUE_BYTES 16384
#define KA_BLOCK_FRAMES 256
#define KA_GAIN_MAX 200
/* Raw PCM is signed 16-bit little-endian, stereo, 48 kHz. */
struct ka_stream {
    unsigned char data[KA_QUEUE_BYTES];
    size_t head,used;
    unsigned gain;
    int active,ended;
};
struct ka_mixer { struct ka_stream streams[KA_STREAMS]; unsigned master; };
void ka_mix_init(struct ka_mixer *);
int ka_stream_open(struct ka_mixer *,unsigned gain);
void ka_stream_close(struct ka_mixer *,unsigned id);
size_t ka_stream_space(const struct ka_stream *);
size_t ka_stream_push(struct ka_stream *,const void *,size_t);
void ka_stream_end(struct ka_stream *);
size_t ka_mix_render(struct ka_mixer *,unsigned char *out,size_t frames);
#endif
