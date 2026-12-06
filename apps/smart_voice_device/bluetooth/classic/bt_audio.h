#ifndef SMART_VOICE_DEVICE_BT_AUDIO_H
#define SMART_VOICE_DEVICE_BT_AUDIO_H

#include "typedef.h"

#define BT_AUDIO_FORMAT_SBC     1
#define BT_AUDIO_FORMAT_AAC     2
#define BT_AUDIO_FORMAT_APTX    3
#define BT_AUDIO_FORMAT_LADC    4
#define BT_AUDIO_FORMAT_CVSD    5
#define BT_AUDIO_FORMAT_MSBC    6

void *earphone_a2dp_audio_codec_open(int media_type, u8 volume);
void earphone_a2dp_audio_codec_close(void);

void *phone_call_begin(void *priv, u8 volume);
void phone_call_end(void);

#endif
