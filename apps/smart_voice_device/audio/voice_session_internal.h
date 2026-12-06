#ifndef VOICE_SESSION_INTERNAL_H
#define VOICE_SESSION_INTERNAL_H

#include "app_config.h"
#include "system/includes.h"
#include "server/audio_server.h"
#include "generic/circular_buf.h"
#include "event/key_event.h"

#define VOICE_SAMPLE_RATE             16000
#define VOICE_RECORD_CHANNEL          1
#define VOICE_SAMPLE_BYTES            2
#define VOICE_MAX_RECORD_SEC          10
#define VOICE_FRAME_SIZE              (VOICE_SAMPLE_RATE / 100 * VOICE_SAMPLE_BYTES * VOICE_RECORD_CHANNEL)
#define VOICE_DMA_BUF_SIZE            (4 * 1024)
#define VOICE_OPUS_BITRATE            24000
#define VOICE_OPUS_FRAME_MS           60
#define VOICE_ADC_GAIN                100
#define VOICE_RECORD_KEY              KEY_CANCLE
#define VOICE_KEY_SCAN_MS             10
#define VOICE_KEY_STABLE_COUNT        2
#define VOICE_WAKEUP_MAX_RECORD_MS    (VOICE_MAX_RECORD_SEC * 1000)
#define VOICE_VAD_START_THRESHOLD_MS  300
#define VOICE_VAD_STOP_THRESHOLD_MS   0
#define VOICE_UPLINK_BUF_SIZE          (16 * 1024)
#define VOICE_UPLINK_FRAME_MAX         1024
#define VOICE_UPLINK_HEADER_SIZE       4
#define VOICE_UPLINK_TASK_NAME         "voice_uplink"
#define VOICE_UPLINK_TASK_PRIORITY     10
#define VOICE_UPLINK_TASK_STACK        2048
#define VOICE_UPLINK_DRAIN_TIMEOUT_MS  200
#define VOICE_BT_REPLY_WAIT_MS         6000
#define VOICE_BT_WAKE_SETTLE_MS        200
#define VOICE_BT_FOCUS_GUARD_MS         200
#define VOICE_CONTINUOUS_RESTART_DELAY_MS  250
#define VOICE_CONTINUOUS_REPLY_TIMEOUT_MS 8000

enum voice_trigger_type {
    VOICE_TRIGGER_NONE = 0,
    VOICE_TRIGGER_KEY,
    VOICE_TRIGGER_WAKEUP,
};

struct voice_session_context {
    struct server *enc_server;
    u16 key_timer_id;
    u16 wakeup_timeout_id;
    u16 server_response_timeout_id;
    u16 bt_focus_reply_wait_timer_id;
    u16 bt_focus_guard_timer_id;
    u16 wakeup_start_delay_timer_id;
    u16 continuous_start_timer_id;
    u16 continuous_reply_timer_id;
    u8 last_raw_key;
    u8 stable_key;
    u8 stable_count;
    u8 report_key;
    u8 trigger;
    u8 vad_enabled;
    u8 speak_started;
    volatile u8 streaming;
    volatile u8 aisp_held;
    volatile u8 bt_focus_held;
    volatile u8 bt_focus_wait_reply;
    volatile u8 wakeup_start_pending;
    volatile u8 continuous_active;
    volatile u8 continuous_followup;
    volatile u8 continuous_wait_reply;
    volatile u8 uplink_running;
    volatile u8 uplink_stop;
    u8 uplink_sem_ready;
    u8 uplink_mutex_ready;
    u8 *uplink_buf;
    cbuffer_t uplink_cbuf;
    OS_SEM uplink_sem;
    OS_MUTEX uplink_mutex;
    int uplink_pid;
    u32 uplink_frame_count;
    u32 uplink_bytes;
    u32 uplink_drop_frames;
};

extern struct voice_session_context voice_session_ctx;

const char *voice_session_trigger_name(u8 trigger);
void voice_session_reset_trigger_state(void);
int voice_session_trigger_stop(u8 trigger);

#endif
