#include "server/audio_server.h"
#include "server/server_core.h"
#include "btstack/avctp_user.h"
#include "app_config.h"
#include "asm/sbc.h"
#include "asm/eq.h"
#include "asm/clock.h"
#include "asm/power_interface.h"
#include "btstack/a2dp_media_codec.h"

#include "bt_manager.h"
#include "bt_audio.h"

#ifdef CONFIG_BT_ENABLE

#define LOG_TAG_CONST        BT
#define LOG_TAG             "[BT]"
#define LOG_ERROR_ENABLE
#define LOG_DEBUG_ENABLE
#define LOG_INFO_ENABLE
#define LOG_DUMP_ENABLE
#define LOG_CLI_ENABLE
#include "debug.h"


#define BT_MUSIC_DECODE

extern int sbc_energy_check(u8 *packet, u16 size);
extern int a2dp_media_get_total_buffer_size(void);
extern void switch_rf_coexistence_config_table(u8 index);

#ifdef BT_MUSIC_DECODE

#define A2DP_CODEC_SBC			0x00
#define A2DP_CODEC_MPEG12		0x01
#define A2DP_CODEC_MPEG24		0x02

#define BT_DEC_RATE_MAX_STEP       100
#define BT_DEC_RATE_INC_STEP       2
#define BT_DEC_RATE_DEC_STEP       2


struct bt_media_vfs_handle {
    u8    format;
    u8    not_mute_cnt;
    u8    a2dp_open;
    u8    ready;
    u16   seqn;
    s16   adjust_step;
    void *p_addr;
    int   p_len;
    int   p_pos;
    void *audio_dec;
    u32   begin_size;
    u32   top_size;
    u32   bottom_size;
};

static struct bt_media_vfs_handle bt_media_vfs_handle;
#define mfs      (&bt_media_vfs_handle)

static void sbc_dec_event_handler(void *priv, int argc, int *argv)
{
    union audio_req req = {0};
    switch (argv[0]) {
    case AUDIO_SERVER_EVENT_END:
        earphone_a2dp_audio_codec_close();
        break;
    default:
        break;
    }
}

#define RB16(b)    (u16)(((u8 *)b)[0] << 8 | (((u8 *)b))[1])

static int get_rtp_header_len(u8 *buf, int len)
{
    int ext, csrc;
    int byte_len;
    int header_len = 0;
    u8 *data = buf;

    if (RB16(buf + 2) != (u16)(mfs->seqn + 1) && mfs->seqn) {
        putchar('K');
    }
    mfs->seqn = RB16(buf + 2);

    csrc = buf[0] & 0x0f;
    ext  = buf[0] & 0x10;

    byte_len = 12 + 4 * csrc;
    buf += byte_len;
    if (ext) {
        ext = (RB16(buf + 2) + 1) << 2;
    }

    header_len = byte_len + ext + 1;
    if (mfs->format == BT_AUDIO_FORMAT_SBC) {
        /*sbc兼容性处理*/
        while (data[header_len] != 0x9c) {
            if (++header_len > len) {
                log_w("sbc warn\n");
                return len;
            }
        }
    }

    if (header_len != byte_len + ext + 1) {
        /* log_w("sbc warn!!!\n"); */
        /* put_buf(data, len); */
    }

    return header_len;
}

static void media_stream_free(void)
{
    if (mfs->p_addr) {
        a2dp_media_free_packet(mfs->p_addr);
        mfs->p_addr = NULL;
        mfs->p_pos = 0;
        mfs->p_len = 0;
    }
}

static int bt_sbc_file_read(void *priv, void *buf, u32 len)
{
    u32 r_len = 0;
    u32 offset = 0;

    do {
        if (!mfs->p_addr) {
            mfs->p_len = a2dp_media_get_packet((u8 **)&mfs->p_addr);
            if (!mfs->p_addr) {
                if (!mfs->a2dp_open) {
                    return 0;
                }
                if (mfs->p_len == -EINVAL) {
                    return -1;
                }
                continue;
            }
            mfs->p_pos = get_rtp_header_len(mfs->p_addr, mfs->p_len);
            if (mfs->p_pos >= len) {
                return 0;
            }
            if (check_a2dp_media_if_mute() && !check_a2dp_media_if_local_mute()) {
                if (a2dp_get_status() == BT_MUSIC_STATUS_STARTING && sbc_energy_check(mfs->p_addr, mfs->p_len) > 1000) {
                    if (++mfs->not_mute_cnt > 50) {
                        bt_music_set_mute_status(0);
                        mfs->not_mute_cnt = 0;
                    }
                }
            } else {
                mfs->not_mute_cnt = 0;
            }
        }

        if (len == (u32) - 1) {	//第一包
            if (0x800 > mfs->p_len && mfs->format == BT_AUDIO_FORMAT_SBC) {
                memcpy(buf, (u8 *)mfs->p_addr, mfs->p_len);
                offset = mfs->p_len;
                media_stream_free();
                break;
            } else {
                if (mfs->format == BT_AUDIO_FORMAT_SBC) {
                    memcpy(buf, (u8 *)mfs->p_addr, 0x20);
                } else {
                    memcpy(buf, (u8 *)mfs->p_addr + mfs->p_pos, 0x20);
                }
                offset = 0x20;
                media_stream_free();
                break;
            }
        }

        if (!mfs->ready) {
            //等待存够100ms才开始解码
            while (a2dp_media_get_remain_play_time(0) < 100) {
                if (!mfs->a2dp_open) {
                    return 0;
                }
                os_time_dly(1);
            }
            mfs->ready = 1;
        }

        r_len = mfs->p_len - mfs->p_pos;
        if (r_len > (len - offset)) {
            r_len = len - offset;
        }

        memcpy((u8 *)buf + offset, (u8 *)mfs->p_addr + mfs->p_pos, r_len);
        mfs->p_pos += r_len;
        offset += r_len;

        if (mfs->p_pos >= mfs->p_len) {
            media_stream_free();
            if (mfs->format == BT_AUDIO_FORMAT_SBC) {
                break;
            }
        }
    } while (offset < len);

    return offset;
}

static int bt_sbc_file_seek(void *priv, u32 offset, int orig)
{
    return 0;
}

static const struct audio_vfs_ops bt_sbc_audio_dec_vfs_ops = {
    .fread = bt_sbc_file_read,
    .fseek = bt_sbc_file_seek,
};

static int bt_sync(void *priv, u32 data_size, u16 *in_rate, u16 *out_rate)
{
    data_size = a2dp_media_get_total_data_len();

    if (data_size < mfs->bottom_size) {
        /* putchar('<'); */
        mfs->adjust_step += BT_DEC_RATE_INC_STEP;
        if (mfs->adjust_step < 0) {
            mfs->adjust_step += BT_DEC_RATE_INC_STEP * 2;
        }
    } else if (data_size > mfs->top_size) {
        /* putchar('>'); */
        mfs->adjust_step -= BT_DEC_RATE_DEC_STEP;
        if (mfs->adjust_step > 0) {
            mfs->adjust_step -= BT_DEC_RATE_DEC_STEP * 2;
        }
    } else {
        /* putchar('='); */
        if (mfs->adjust_step > 0) {
            mfs->adjust_step -= (mfs->adjust_step * BT_DEC_RATE_INC_STEP) / BT_DEC_RATE_MAX_STEP;
            if (mfs->adjust_step > 0) {
                mfs->adjust_step--;
            }
        } else if (mfs->adjust_step < 0) {
            mfs->adjust_step += ((0 - mfs->adjust_step) * BT_DEC_RATE_DEC_STEP) / BT_DEC_RATE_MAX_STEP;
            if (mfs->adjust_step < 0) {
                mfs->adjust_step++;
            }
        }
    }

    if (mfs->adjust_step < -BT_DEC_RATE_MAX_STEP) {
        mfs->adjust_step = -BT_DEC_RATE_MAX_STEP;
        /* putchar('{'); */
    } else if (mfs->adjust_step > BT_DEC_RATE_MAX_STEP) {
        mfs->adjust_step = BT_DEC_RATE_MAX_STEP;
        /* putchar('}'); */
    }

    *out_rate += mfs->adjust_step;

    return 0;
}

void *earphone_a2dp_audio_codec_open(int media_type, u8 volume)
{
    union audio_req req = {0};
    int err = 0;

#ifdef CONFIG_WIFI_ENABLE
    switch_rf_coexistence_config_table(6);
#endif

    mfs->audio_dec = server_open("audio_server", "dec");
    if (!mfs->audio_dec) {
        return NULL;
    }

    /*播放事件注册(这个可以先不用加,根据需要添加)*/
    server_register_event_handler(mfs->audio_dec, mfs, sbc_dec_event_handler);

    switch (media_type) {
    case A2DP_CODEC_SBC:
        req.dec.dec_type = "sbc";
        mfs->format = BT_AUDIO_FORMAT_SBC;
        break;
    case A2DP_CODEC_MPEG24:
        req.dec.dec_type = "aac";
        mfs->format = BT_AUDIO_FORMAT_AAC;
        break;
    }

    req.dec.cmd             = AUDIO_DEC_OPEN;
    req.dec.volume          = volume ? volume : bt_audio_volume_get();
    req.dec.output_buf      = NULL;
    req.dec.output_buf_len  = 2 * 1024;
    req.dec.channel         = 0;
    req.dec.sample_rate     = 0;
    req.dec.vfs_ops         = &bt_sbc_audio_dec_vfs_ops;
#if defined CONFIG_AUDIO_DEC_PLAY_SOURCE
    req.dec.sample_source   = CONFIG_AUDIO_DEC_PLAY_SOURCE;
#else
    req.dec.sample_source   = "dac";
#endif
#if defined CONFIG_AUDIO_MIX_ENABLE
    req.dec.attr            = AUDIO_ATTR_REAL_TIME;
    req.dec.dec_sync        = bt_sync;
#endif
    if (media_type == A2DP_CODEC_MPEG24) {
        req.dec.attr        |= AUDIO_ATTR_BT_AAC_EN;
    }
#if TCFG_EQ_ENABLE
#if defined EQ_CORE_V1
    req.dec.attr            |= AUDIO_ATTR_EQ_EN;
#if TCFG_LIMITER_ENABLE
    req.dec.attr           |= AUDIO_ATTR_EQ32BIT_EN;
#endif
#if TCFG_DRC_ENABLE
    req.dec.attr           |= AUDIO_ATTR_DRC_EN;
#endif
#else
    struct eq_s_attr eq_attr = {0};
    extern void set_eq_req_attr_parm(struct eq_s_attr * eq_attr);
    extern void *get_eq_hdl(void);
    set_eq_req_attr_parm(&eq_attr);
    req.dec.eq_attr = &eq_attr;
    req.dec.eq_hdl = get_eq_hdl();
#endif
#endif

    mfs->a2dp_open = 1;

    err = server_request(mfs->audio_dec, AUDIO_REQ_DEC, &req);
    if (err) {
        mfs->a2dp_open = 0;
        server_close(mfs->audio_dec);
        mfs->audio_dec = NULL;
        return NULL;
    }

    mfs->seqn = 0;
    mfs->adjust_step = 0;

    int a2dp_total_size = a2dp_media_get_total_buffer_size();
    mfs->begin_size = a2dp_total_size * 6 / 10;
    mfs->top_size = a2dp_total_size / 2;
    mfs->bottom_size = a2dp_total_size * 3 / 10;

    req.dec.cmd = AUDIO_DEC_START;
    server_request(mfs->audio_dec, AUDIO_REQ_DEC, &req);

    return mfs->audio_dec;
}

void earphone_a2dp_audio_codec_close(void)
{
    union audio_req req = {0};

    mfs->a2dp_open = 0;

#ifdef CONFIG_WIFI_ENABLE
    switch_rf_coexistence_config_table(0);
#endif

    if (!mfs->audio_dec) {
        return;
    }

    req.dec.cmd = AUDIO_DEC_STOP;
    server_request(mfs->audio_dec, AUDIO_REQ_DEC, &req);

    server_close(mfs->audio_dec);
    media_stream_free();

    mfs->audio_dec = NULL;
    mfs->ready = 0;
}

#endif

#endif
