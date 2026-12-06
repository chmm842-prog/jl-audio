#include "audio_capture.h"
#include "audio_uplink.h"
#include "voice_session_internal.h"
#include "websocket_client.h"

#define LOG_TAG_CONST AUDIO_CAPTURE
#define LOG_TAG "[AUDIO_CAPTURE]"
#define LOG_ERROR_ENABLE
#define LOG_INFO_ENABLE
#include "debug.h"

#define __this (&voice_session_ctx)

static int audio_capture_stream_vfs_fwrite(void *file, void *data, u32 len)
{
    if (!__this->streaming || !data || !len)
    {
        return len;
    }

    if (audio_uplink_push(data, len))
    {
        __this->uplink_drop_frames++;
    }

    return len;
}

static int audio_capture_vfs_fclose(void *file)
{
    return 0;
}

static const struct audio_vfs_ops audio_capture_stream_vfs_ops = {
    .fwrite = audio_capture_stream_vfs_fwrite,
    .fclose = audio_capture_vfs_fclose,
};

static void audio_capture_enc_event_handler(void *priv, int argc, int *argv)
{
    switch (argv[0])
    {
    case AUDIO_SERVER_EVENT_ERR:
        log_error("enc error");
        if (__this->trigger == VOICE_TRIGGER_WAKEUP)
        {
            voice_session_trigger_stop(VOICE_TRIGGER_WAKEUP);
        }
        else if (__this->streaming)
        {
            audio_capture_stream_stop();
        }
        break;
    case AUDIO_SERVER_EVENT_END:
        log_info("enc end");
        if (__this->trigger == VOICE_TRIGGER_WAKEUP)
        {
            voice_session_trigger_stop(VOICE_TRIGGER_WAKEUP);
        }
        else if (__this->streaming)
        {
            audio_capture_stream_stop();
        }
        break;
    case AUDIO_SERVER_EVENT_SPEAK_START:
        if (__this->vad_enabled)
        {
            __this->speak_started = 1;
            log_info("vad speak start");
        }
        break;
    case AUDIO_SERVER_EVENT_SPEAK_STOP:
        if (__this->vad_enabled && __this->trigger == VOICE_TRIGGER_WAKEUP)
        {
            log_info("vad speak stop");
            voice_session_trigger_stop(VOICE_TRIGGER_WAKEUP);
        }
        break;
    default:
        break;
    }
}

int audio_capture_stream_start(u8 trigger, u8 use_vad)
{
    int err;
    union audio_req req = {0};

    if (__this->streaming)
    {
        return 0;
    }

    if (!websocket_client_is_ready())
    {
        log_error("voice ws not ready");
        return -1;
    }

    __this->uplink_frame_count = 0;
    __this->uplink_bytes = 0;
    __this->uplink_drop_frames = 0;

    if (websocket_client_send_listen_start())
    {
        log_error("listen start fail");
        return -1;
    }

    if (audio_uplink_start())
    {
        websocket_client_send_listen_stop(1);
        return -1;
    }

    __this->enc_server = server_open("audio_server", "enc");
    if (!__this->enc_server)
    {
        log_error("enc server open fail");
        audio_uplink_stop(0);
        websocket_client_send_listen_stop(1);
        return -1;
    }
    server_register_event_handler_to_task(__this->enc_server, NULL,
                                          audio_capture_enc_event_handler,
                                          "app_core");
    __this->streaming = 1;
    __this->trigger = trigger;
    __this->vad_enabled = use_vad ? 1 : 0;
    __this->speak_started = 0;

    req.enc.cmd = AUDIO_ENC_OPEN;
    req.enc.channel = VOICE_RECORD_CHANNEL;
    req.enc.volume = VOICE_ADC_GAIN;
    req.enc.output_buf = NULL;
    req.enc.output_buf_len = VOICE_DMA_BUF_SIZE;
    req.enc.sample_rate = VOICE_SAMPLE_RATE;
    req.enc.format = "opus";
    req.enc.bitrate = VOICE_OPUS_BITRATE;
    req.enc.format_mode = 0;
    req.enc.frame_ms = VOICE_OPUS_FRAME_MS;
    req.enc.sample_source = "mic";
    req.enc.vfs_ops = &audio_capture_stream_vfs_ops;
    req.enc.file = (FILE *)__this;
    req.enc.msec = 0;
    req.enc.use_vad = use_vad ? 1 : 0;
    if (use_vad)
    {
        req.enc.vad_auto_refresh = 1;
        req.enc.vad_start_threshold = VOICE_VAD_START_THRESHOLD_MS;
        req.enc.vad_stop_threshold = VOICE_VAD_STOP_THRESHOLD_MS;
    }
    req.enc.channel_bit_map = BIT(CONFIG_AUDIO_ADC_CHANNEL_L);

    err = server_request(__this->enc_server, AUDIO_REQ_ENC, &req);
    if (err)
    {
        log_error("opus enc open fail: %d", err);
        goto __err;
    }

    req.enc.cmd = AUDIO_ENC_START;
    err = server_request(__this->enc_server, AUDIO_REQ_ENC, &req);
    if (err)
    {
        log_error("opus enc start fail: %d", err);
        goto __err;
    }

    log_info("ws opus record start: trigger=%s, vad=%d, bitrate=%d, frame=%dms",
             voice_session_trigger_name(trigger),
             use_vad,
             VOICE_OPUS_BITRATE,
             VOICE_OPUS_FRAME_MS);
    return 0;

__err:
    __this->streaming = 0;
    voice_session_reset_trigger_state();
    if (__this->enc_server)
    {
        server_close(__this->enc_server);
        __this->enc_server = NULL;
    }
    audio_uplink_stop(0);
    websocket_client_send_listen_stop(1);
    return -1;
}

int audio_capture_stream_stop(void)
{
    union audio_req req = {0};

    if (!__this->streaming && !__this->enc_server)
    {
        return 0;
    }
    __this->streaming = 0;

    if (__this->enc_server)
    {
        req.enc.cmd = AUDIO_ENC_STOP;
        server_request(__this->enc_server, AUDIO_REQ_ENC, &req);
        server_close(__this->enc_server);
        __this->enc_server = NULL;
    }

    audio_uplink_stop(1);
    websocket_client_send_listen_stop(1);
    log_info("ws opus record stop: %d frames, %d bytes, drop=%d",
             __this->uplink_frame_count,
             __this->uplink_bytes,
             __this->uplink_drop_frames);
    voice_session_reset_trigger_state();
    return 0;
}

