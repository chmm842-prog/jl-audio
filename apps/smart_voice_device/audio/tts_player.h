#ifndef TTS_PLAYER_H
#define TTS_PLAYER_H

#include "system/includes.h"

int tts_player_start(void);
int tts_player_stop(void);
int tts_player_finish(void);
int tts_player_push_opus(const void *data, u32 len);
int tts_player_is_running(void);
int tts_player_is_playing(void);

#endif
