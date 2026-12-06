#include "audio_uplink.h"
#include "voice_session_internal.h"
#include "websocket_client.h"

#define LOG_TAG_CONST AUDIO_UPLINK
#define LOG_TAG "[AUDIO_UPLINK]"
#define LOG_ERROR_ENABLE
#define LOG_INFO_ENABLE
#include "debug.h"

#define __this (&voice_session_ctx)
static void audio_uplink_lock_init(void)
{
    if (!__this->uplink_mutex_ready)
    {
        os_mutex_create(&__this->uplink_mutex);
        __this->uplink_mutex_ready = 1;
    }
}

static int audio_uplink_buf_prepare(void)
{
    if (__this->uplink_buf)
    {
        return 0;
    }

    __this->uplink_buf = malloc(VOICE_UPLINK_BUF_SIZE);
    if (!__this->uplink_buf)
    {
        log_error("ws uplink buf alloc fail: %d", VOICE_UPLINK_BUF_SIZE);
        return -1;
    }

    cbuf_init(&__this->uplink_cbuf, __this->uplink_buf, VOICE_UPLINK_BUF_SIZE);
    return 0;
}

static int audio_uplink_read_frame(u8 *buf, u32 buf_len, u32 *out_len)
{
    u8 hdr[VOICE_UPLINK_HEADER_SIZE];
    u32 len;

    if (!buf || !out_len)
    {
        return -1;
    }

    *out_len = 0;
    audio_uplink_lock_init();
    os_mutex_pend(&__this->uplink_mutex, 0);

    if (cbuf_get_data_size(&__this->uplink_cbuf) < VOICE_UPLINK_HEADER_SIZE)
    {
        os_mutex_post(&__this->uplink_mutex);
        return 0;
    }

    cbuf_read(&__this->uplink_cbuf, hdr, sizeof(hdr));
    len = ((u32)hdr[0] << 24) | ((u32)hdr[1] << 16) | ((u32)hdr[2] << 8) | hdr[3];
    if (!len || len > buf_len)
    {
        cbuf_clear(&__this->uplink_cbuf);
        os_mutex_post(&__this->uplink_mutex);
        log_error("ws uplink bad frame len: %d", len);
        return -1;
    }

    if (cbuf_get_data_size(&__this->uplink_cbuf) < len)
    {
        cbuf_clear(&__this->uplink_cbuf);
        os_mutex_post(&__this->uplink_mutex);
        log_error("ws uplink broken frame: %d", len);
        return -1;
    }

    cbuf_read(&__this->uplink_cbuf, buf, len);
    os_mutex_post(&__this->uplink_mutex);

    *out_len = len;
    return 0;
}

static int audio_uplink_has_data(void)
{
    int has_data;

    audio_uplink_lock_init();
    os_mutex_pend(&__this->uplink_mutex, 0);
    has_data = cbuf_get_data_size(&__this->uplink_cbuf) > 0;
    os_mutex_post(&__this->uplink_mutex);

    return has_data;
}

static void audio_uplink_task(void *priv)
{
    u8 frame[VOICE_UPLINK_FRAME_MAX];
    u32 len;

    (void)priv;
    log_info("ws uplink task start");

    while (!__this->uplink_stop || audio_uplink_has_data())
    {
        len = 0;
        if (audio_uplink_read_frame(frame, sizeof(frame), &len) || !len)
        {
            os_sem_pend(&__this->uplink_sem, 10);
            continue;
        }

        if (websocket_client_send_binary(frame, len))
        {
            __this->uplink_drop_frames++;
        }
        else
        {
            __this->uplink_frame_count++;
            __this->uplink_bytes += len;
        }
    }

    __this->uplink_running = 0;
    __this->uplink_pid = 0;
    log_info("ws uplink task stop");
}

int audio_uplink_start(void)
{
    if (__this->uplink_running || __this->uplink_pid)
    {
        log_error("ws uplink already running");
        return -1;
    }

    if (audio_uplink_buf_prepare())
    {
        return -1;
    }

    audio_uplink_lock_init();
    os_mutex_pend(&__this->uplink_mutex, 0);
    cbuf_clear(&__this->uplink_cbuf);
    os_mutex_post(&__this->uplink_mutex);

    if (!__this->uplink_sem_ready)
    {
        os_sem_create(&__this->uplink_sem, 0);
        __this->uplink_sem_ready = 1;
    }
    else
    {
        os_sem_set(&__this->uplink_sem, 0);
    }

    __this->uplink_stop = 0;
    __this->uplink_running = 1;
    if (thread_fork(VOICE_UPLINK_TASK_NAME,
                    VOICE_UPLINK_TASK_PRIORITY,
                    VOICE_UPLINK_TASK_STACK,
                    0,
                    &__this->uplink_pid,
                    audio_uplink_task,
                    NULL) != OS_NO_ERR)
    {
        __this->uplink_running = 0;
        __this->uplink_pid = 0;
        log_error("ws uplink task start fail");
        return -1;
    }

    return 0;
}

void audio_uplink_stop(u8 drain)
{
    u32 timeout = drain ? VOICE_UPLINK_DRAIN_TIMEOUT_MS : 20;

    if (!__this->uplink_running && !__this->uplink_pid)
    {
        return;
    }

    __this->uplink_stop = 1;
    os_sem_post(&__this->uplink_sem);

    while ((__this->uplink_running || __this->uplink_pid) && timeout--)
    {
        os_sem_post(&__this->uplink_sem);
        os_time_dly(1);
    }

    if (__this->uplink_running || __this->uplink_pid)
    {
        log_error("ws uplink task stop timeout");
    }
}

int audio_uplink_push(const void *data, u32 len)
{
    u8 hdr[VOICE_UPLINK_HEADER_SIZE];
    u32 need_len = len + VOICE_UPLINK_HEADER_SIZE;
    u32 wlen;

    if (!__this->uplink_running || __this->uplink_stop || !data || !len)
    {
        return -1;
    }

    if (len > VOICE_UPLINK_FRAME_MAX)
    {
        log_error("ws uplink frame too large: %d", len);
        return -1;
    }

    hdr[0] = (len >> 24) & 0xff;
    hdr[1] = (len >> 16) & 0xff;
    hdr[2] = (len >> 8) & 0xff;
    hdr[3] = len & 0xff;

    audio_uplink_lock_init();
    os_mutex_pend(&__this->uplink_mutex, 0);
    if (!cbuf_is_write_able(&__this->uplink_cbuf, need_len))
    {
        os_mutex_post(&__this->uplink_mutex);
        return -1;
    }

    wlen = cbuf_write(&__this->uplink_cbuf, hdr, sizeof(hdr));
    wlen += cbuf_write(&__this->uplink_cbuf, (void *)data, len);
    os_mutex_post(&__this->uplink_mutex);

    if (wlen != need_len)
    {
        log_error("ws uplink cbuf write fail: %d/%d", wlen, need_len);
        return -1;
    }

    os_sem_post(&__this->uplink_sem);
    return 0;
}

