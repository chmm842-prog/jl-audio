#ifndef VOICE_SESSION_H
#define VOICE_SESSION_H

#include "typedef.h"

/* Initialize or shut down the voice capture and interaction pipeline. */
int voice_session_init(void);
void voice_session_deinit(void);

/* Entry points used by the local wake-word path. */
int voice_session_wakeup_start(void);
int voice_session_wakeup_stop(void);

/* Notifications from the server transport and TTS player. */
void voice_session_on_server_response(void);
void voice_session_on_tts_start(void);
void voice_session_on_tts_stop(void);

void voice_session_dump_status(void);

#endif
