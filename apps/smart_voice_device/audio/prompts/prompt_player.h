#ifndef SMART_VOICE_DEVICE_PROMPT_PLAYER_H
#define SMART_VOICE_DEVICE_PROMPT_PLAYER_H

/* Play a packaged prompt such as "BtSucceed.mp3". */
int prompt_player_play(const char *file_name);
int prompt_player_stop(void);
int prompt_player_is_running(void);

#endif
