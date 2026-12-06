#ifndef RADAR_R60ABD1_H
#define RADAR_R60ABD1_H

#include "typedef.h"

struct radar_r60abd1_data {
    u8 presence;
    u8 motion;
    u8 body_movement;
    u16 distance_cm;
    u16 heart_rate_x10;
    u16 breath_rate_x10;
    u8 sleep_state;
    s16 pos_x_mm;
    s16 pos_y_mm;
    s16 pos_z_mm;
    u8 heart_waveform;
    u8 breath_waveform;
    u32 update_ms;
    u32 rx_bytes;
    u32 frame_count;
    u32 checksum_errors;
};

int radar_r60abd1_init(void);
int radar_r60abd1_get_data(struct radar_r60abd1_data *out);
int radar_r60abd1_input_bytes(const u8 *data, u16 len);
int radar_r60abd1_send_command(u8 ctrl, u8 cmd, u8 value);

#endif
