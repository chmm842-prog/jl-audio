#ifndef AUDIO_UPLINK_H
#define AUDIO_UPLINK_H

#include "typedef.h"

int audio_uplink_start(void);
void audio_uplink_stop(u8 drain);
int audio_uplink_push(const void *data, u32 len);

#endif
