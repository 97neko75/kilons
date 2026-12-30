#ifndef KILONS_AUDIO_TONE_H
#define KILONS_AUDIO_TONE_H
#include <stddef.h>
/* Generate a half-second 440 Hz stereo PCM test tone in bounded blocks. */
typedef int (*tone_write_fn)(void *,const unsigned char *,size_t);
int tone_play(tone_write_fn,void *);
#endif
