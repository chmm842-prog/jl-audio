#ifndef AUDIO_CAPTURE_H
#define AUDIO_CAPTURE_H

#include "typedef.h"

int audio_capture_stream_start(u8 trigger, u8 use_vad);
int audio_capture_stream_stop(void);

#endif
