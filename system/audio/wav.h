#ifndef KILONS_WAV_H
#define KILONS_WAV_H
#include <stddef.h>
#include <stdint.h>
/* RIFF PCM 8/16/24/32 and extensible PCM, mono or stereo. Callbacks may
 * return short reads. Output contains 48 kHz stereo S16_LE. */
typedef long (*wav_read_fn)(void *,void *,size_t);
typedef int (*wav_output_fn)(void *,const unsigned char *,size_t);
int wav_play(wav_read_fn,void *,wav_output_fn,void *);
/* Build a canonical 48 kHz stereo S16_LE RIFF header for recorded PCM. */
int wav_pcm16_header(unsigned char header[44],uint32_t data_bytes);
#endif
