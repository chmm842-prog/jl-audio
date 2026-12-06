#ifndef SMART_VOICE_DEVICE_BT_MANAGER_H
#define SMART_VOICE_DEVICE_BT_MANAGER_H

#include "typedef.h"

struct sys_event;

void bt_music_set_mute_status(u8 mute);
void bt_music_local_volume_set(u8 volume);
void bt_music_local_mute_set(u8 mute);
int bt_music_ai_pause(void);
void bt_music_ai_resume(void);
int check_a2dp_media_if_mute(void);
int check_a2dp_media_if_local_mute(void);
void phonebook_packet_handler(u8 type, const u8 *name, const u8 *number, const u8 *date);
u8 get_esco_packet_dump(void);
int get_a2dp_drop_frame_timer(void);
u8 bt_audio_volume_get(void);
void bt_audio_volume_set(u8 volume);

void bt_ble_module_init(void);
void bt_connection_enable(void);
void bt_delete_power_off_timer(void);
void bt_connection_disable(void);
int bt_music_set_enable(u8 enable);
void bredr_a2dp_open_and_close(void);
void bredr_hfp_open_and_close(void);
void bt_wait_phone_connect_control_ext(u8 inquiry_en, u8 page_scan_en);

int bt_event_handler(struct sys_event *event);

#endif
