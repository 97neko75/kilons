#ifndef KILONS_MIXER_MODEL_H
#define KILONS_MIXER_MODEL_H
/* OSS stereo volumes use left in the low byte and right in the high byte. */
int kg_mixer_pack(int left,int right);
int kg_mixer_channel(int packed,int channel);
int kg_mixer_adjust(int packed,int channel,int delta);
int kg_mixer_set(int packed,int channel,int value);
#endif
