#include "tts_player.h"
#include "voice_session.h"
#include "server/audio_server.h"
#include "generic/circular_buf.h"
#include "os/os_api.h"

#define LOG_TAG_CONST    TTS_PLAYER
#define LOG_TAG          "[TTS_PLAYER]"
#define LOG_ERROR_ENABLE
#define LOG_INFO_ENABLE
#include "debug.h"

#define TTS_PLAYER_STREAM_BUF_SIZE   (32 * 1024)
#define TTS_PLAYER_PACKET_HDR_SIZE   8
#define TTS_PLAYER_PACKET_MAX        1024
#define TTS_PLAYER_READ_TIMEOUT      50
#define TTS_PLAYER_DAC_VOLUME        85
#define TTS_PLAYER_DMA_BUF_SIZE      (8 * 1024)
#define TTS_PLAYER_PREBUFFER_FRAMES  6
#define TTS_PLAYER_FIRST_FRAME_TIMEOUT_MS 6000
#define TTS_PLAYER_DRAIN_TIMEOUT_MS       2000

enum tts_player_state {
    TTS_PLAYER_IDLE = 0,
    TTS_PLAYER_BUFFERING,
    TTS_PLAYER_PLAYING,
    TTS_PLAYER_DRAINING,
};

struct tts_player_ctx {
    struct server *dec_server;
    u8 *stream_buf;
    cbuffer_t stream_cbuf;
    OS_SEM data_sem;
    u8 sem_init;
    volatile u8 active;
    volatile u8 input_done;
    volatile u8 stopping;
    volatile u8 waiting;
    volatile u8 state;
    u32 pushed_frames;
    u32 pushed_bytes;
    u32 drop_frames;
    u16 first_frame_timer;
    u16 drain_timer;
};

static struct tts_player_ctx tts_player_ctx = {0};
#define __this (&tts_player_ctx)

static void tts_player_first_frame_timer_stop(void)
{
    if (__this->first_frame_timer) {
        sys_timeout_del(__this->first_frame_timer);
        __this->first_frame_timer = 0;
    }
}

static void tts_player_first_frame_timeout(void *priv)
{
    (void)priv;
    __this->first_frame_timer = 0;
    if (__this->active && !__this->pushed_frames) {
        log_error("first opus frame timeout");
        tts_player_stop();
    }
}

static void tts_player_first_frame_timer_start(void)
{
    tts_player_first_frame_timer_stop();
    __this->first_frame_timer = sys_timeout_add(NULL, tts_player_first_frame_timeout,
                                                TTS_PLAYER_FIRST_FRAME_TIMEOUT_MS);
}

static void tts_player_drain_timer_stop(void)
{
    if (__this->drain_timer) {
        sys_timeout_del(__this->drain_timer);
        __this->drain_timer = 0;
    }
}

static void tts_player_drain_timeout(void *priv)
{
    (void)priv;
    __this->drain_timer = 0;
    if (__this->active && __this->state == TTS_PLAYER_DRAINING) {
        log_error("drain timeout, force stop");
        tts_player_stop();
    }
}

static void tts_player_drain_timer_start(void)
{
    tts_player_drain_timer_stop();
    __this->drain_timer = sys_timeout_add(NULL, tts_player_drain_timeout,
                                          TTS_PLAYER_DRAIN_TIMEOUT_MS);
    if (!__this->drain_timer) {
        log_error("drain timeout add fail");
        tts_player_stop();
    }
}

static int tts_player_vfs_fread(void *file, void *data, u32 len)
{
    u32 data_len;
    u32 read_len;

    (void)file;
    if (!data || !len) {
        return 0;
    }

    do {
        data_len = cbuf_get_data_size(&__this->stream_cbuf);
        read_len = data_len > len ? len : data_len;
        if (read_len) {
            return cbuf_read(&__this->stream_cbuf, data, read_len);
        }

        if (__this->input_done || __this->state == TTS_PLAYER_DRAINING) {
            return 0;
        }

        __this->waiting = 1;
        os_sem_pend(&__this->data_sem, TTS_PLAYER_READ_TIMEOUT);
        __this->waiting = 0;
    } while (__this->active);

    return 0;
}

static int tts_player_vfs_fclose(void *file)
{
    (void)file;
    return 0;
}

static int tts_player_vfs_fseek(void *file, u32 offset, int seek_mode)
{
    (void)file;
    (void)offset;
    (void)seek_mode;
    return 0;
}

static int tts_player_vfs_ftell(void *file)
{
    (void)file;
    return 0;
}

static int tts_player_vfs_flen(void *file)
{
    (void)file;
    return 0;
}

static const struct audio_vfs_ops tts_player_vfs_ops = {
    .fread  = tts_player_vfs_fread,
    .fseek  = tts_player_vfs_fseek,
    .ftell  = tts_player_vfs_ftell,
    .flen   = tts_player_vfs_flen,
    .fclose = tts_player_vfs_fclose,
};

static void tts_player_dec_event_handler(void *priv, int argc, int *argv)
{
    (void)priv;

    switch (argv[0]) {
    case AUDIO_SERVER_EVENT_ERR:
        log_error("dec error");
        tts_player_stop();
        break;
    case AUDIO_SERVER_EVENT_END:
        log_info("dec end");
        tts_player_stop();
        break;
    default:
        break;
    }
}

static void tts_player_reset_stream_state(void)
{
    cbuf_clear(&__this->stream_cbuf);
    __this->pushed_frames = 0;
    __this->pushed_bytes = 0;
    __this->drop_frames = 0;
    __this->input_done = 0;
    __this->waiting = 0;
}

static int tts_player_prepare_stream_buf(void)
{
    if (__this->stream_buf) {
        return 0;
    }

    __this->stream_buf = malloc(TTS_PLAYER_STREAM_BUF_SIZE);
    if (!__this->stream_buf) {
        log_error("alloc stream buf fail: %d", TTS_PLAYER_STREAM_BUF_SIZE);
        return -1;
    }

    cbuf_init(&__this->stream_cbuf, __this->stream_buf, TTS_PLAYER_STREAM_BUF_SIZE);
    return 0;
}

static int tts_player_decoder_start(void)
{
    int err;
    union audio_req req = {0};

    if (__this->dec_server) {
        return 0;
    }

    __this->dec_server = server_open("audio_server", "dec");
    if (!__this->dec_server) {
        log_error("dec server open fail");
        return -1;
    }
    server_register_event_handler_to_task(__this->dec_server, NULL, tts_player_dec_event_handler, "app_core");

    req.dec.cmd = AUDIO_DEC_OPEN;
    req.dec.channel = 0;
    req.dec.volume = TTS_PLAYER_DAC_VOLUME;
    req.dec.output_buf = NULL;
    req.dec.output_buf_len = TTS_PLAYER_DMA_BUF_SIZE;
    req.dec.sample_rate = 0;
    req.dec.attr |= AUDIO_ATTR_OPUS_RAWDTF_TYPE;
    req.dec.dec_type = "opus";
    req.dec.sample_source = "dac";
    req.dec.vfs_ops = &tts_player_vfs_ops;
    req.dec.file = (FILE *)__this;
    req.dec.priority = 1;

    err = server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
    if (err) {
        log_error("dec open fail: %d", err);
        goto __err;
    }

    req.dec.cmd = AUDIO_DEC_START;
    err = server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
    if (err) {
        log_error("dec start fail: %d", err);
        goto __err;
    }

    __this->state = __this->input_done ? TTS_PLAYER_DRAINING : TTS_PLAYER_PLAYING;
    log_info("downlink decoder start: prebuffer=%d frames", __this->pushed_frames);
    return 0;

__err:
    if (__this->dec_server) {
        server_close(__this->dec_server);
        __this->dec_server = NULL;
    }
    return -1;
}

int tts_player_start(void)
{
    tts_player_drain_timer_stop();

    if (__this->active) {
        tts_player_reset_stream_state();
        if (__this->dec_server) {
            tts_player_stop();
        }
    }

    if (tts_player_prepare_stream_buf()) {
        return -1;
    }

    tts_player_reset_stream_state();
    if (!__this->sem_init) {
        os_sem_create(&__this->data_sem, 0);
        __this->sem_init = 1;
    } else {
        os_sem_set(&__this->data_sem, 0);
    }

    __this->active = 1;
    __this->stopping = 0;
    __this->state = TTS_PLAYER_BUFFERING;
    tts_player_first_frame_timer_start();
    log_info("downlink buffering: threshold=%d frames", TTS_PLAYER_PREBUFFER_FRAMES);
    return 0;
}

int tts_player_stop(void)
{
    union audio_req req = {0};
    struct server *dec_server;

    tts_player_first_frame_timer_stop();
    tts_player_drain_timer_stop();

    if (!__this->active && !__this->dec_server) {
        return 0;
    }

    if (__this->stopping) {
        return 0;
    }
    __this->stopping = 1;
    __this->active = 0;
    __this->input_done = 1;
    __this->state = TTS_PLAYER_IDLE;
    os_sem_post(&__this->data_sem);

    dec_server = __this->dec_server;
    __this->dec_server = NULL;
    if (dec_server) {
        req.dec.cmd = AUDIO_DEC_STOP;
        server_request(dec_server, AUDIO_REQ_DEC, &req);
        server_close(dec_server);
    }

    cbuf_clear(&__this->stream_cbuf);
    log_info("downlink stop: frames=%d bytes=%d drop=%d",
             __this->pushed_frames,
             __this->pushed_bytes,
             __this->drop_frames);
    __this->stopping = 0;
    voice_session_on_tts_stop();
    return 0;
}

int tts_player_finish(void)
{
    if (!__this->active) {
        return 0;
    }

    __this->input_done = 1;
    __this->state = TTS_PLAYER_DRAINING;
    tts_player_drain_timer_start();

    /* tts_player_drain_timer_start() may force-stop on allocation failure. */
    if (!__this->active) {
        return -1;
    }

    if (!__this->dec_server) {
        if (__this->pushed_frames) {
            if (tts_player_decoder_start()) {
                tts_player_stop();
                return -1;
            }
        } else {
            tts_player_stop();
            return 0;
        }
    }

    os_sem_post(&__this->data_sem);
    log_info("downlink draining: frames=%d bytes=%d timeout=%dms",
             __this->pushed_frames,
             __this->pushed_bytes,
             TTS_PLAYER_DRAIN_TIMEOUT_MS);
    return 0;
}

int tts_player_push_opus(const void *data, u32 len)
{
    u8 hdr[TTS_PLAYER_PACKET_HDR_SIZE];

    if (!data || !len) {
        return -1;
    }
    if (!__this->active) {
        if (tts_player_start()) {
            return -1;
        }
    }
    if (!__this->pushed_frames) {
        tts_player_first_frame_timer_stop();
    }

    if (__this->input_done || __this->state == TTS_PLAYER_DRAINING) {
        log_error("drop late opus frame: %d", len);
        __this->drop_frames++;
        return -1;
    }

    if (len > TTS_PLAYER_PACKET_MAX) {
        log_error("opus frame too large: %d", len);
        __this->drop_frames++;
        return -1;
    }

    if (!cbuf_is_write_able(&__this->stream_cbuf, len + TTS_PLAYER_PACKET_HDR_SIZE)) {
        log_error("stream cbuf full: need=%d", len + TTS_PLAYER_PACKET_HDR_SIZE);
        __this->drop_frames++;
        return -1;
    }

    hdr[0] = (len >> 24) & 0xff;
    hdr[1] = (len >> 16) & 0xff;
    hdr[2] = (len >> 8) & 0xff;
    hdr[3] = len & 0xff;
    hdr[4] = 0;
    hdr[5] = 0;
    hdr[6] = 0;
    hdr[7] = 0;

    cbuf_write(&__this->stream_cbuf, hdr, sizeof(hdr));
    cbuf_write(&__this->stream_cbuf, (void *)data, len);
    __this->pushed_frames++;
    __this->pushed_bytes += len;
    if (__this->waiting) {
        os_sem_post(&__this->data_sem);
    }

    if (__this->state == TTS_PLAYER_BUFFERING &&
        __this->pushed_frames >= TTS_PLAYER_PREBUFFER_FRAMES) {
        return tts_player_decoder_start();
    }
    return 0;
}

int tts_player_is_running(void)
{
    return __this->active ? 1 : 0;
}

int tts_player_is_playing(void)
{
    return (__this->state == TTS_PLAYER_PLAYING || __this->state == TTS_PLAYER_DRAINING) ? 1 : 0;
}
