#include "server/audio_server.h"
#include "server/server_core.h"
#include "btstack/avctp_user.h"
#include "app_config.h"
#include "asm/sbc.h"
#include "asm/eq.h"
#include "asm/clock.h"
#include "asm/power_interface.h"
#include "btstack/a2dp_media_codec.h"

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


#define BT_PHONE_DECODE

extern void switch_rf_coexistence_config_table(u8 index);

#ifdef BT_PHONE_DECODE

#define AEC_MIX_DATA_TO_SD 0 //将蓝牙通话mic、dac和aec的混合数据写到sd卡里,3channel(mic,dac,aec)

#if AEC_MIX_DATA_TO_SD
#define READSIZE 128
#define MIX_DATA_LEN (128*3*2)  //AEC READSIZE = 128, 3:channel, 2:s16
#endif

extern void lmp_private_free_esco_packet(void *packet);
extern void *lmp_private_get_esco_packet(int *len, u32 *hash);
extern int lmp_private_send_esco_packet(void *priv, u8 *packet, int len);
extern u32 lmp_private_get_tx_remain_buffer(void);

struct bt_phone_vfs_handle {
    u8    state;
    u8    format;
    u8    mute;
    u8    lmp_open;
    void *p_addr;
    int   p_len;
    int   p_pos;
    int	  offset;
    void *buffer;
    int   frame_offset;
    int   frame_len;
    void *audio_dec;
    void *audio_enc;
#if AEC_MIX_DATA_TO_SD
    FILE *fd;
    void *cache_buf;
    OS_SEM w_sem;
    cbuffer_t save_cbuf;
    s16 cache[READSIZE * 3];
#endif
};

static struct bt_phone_vfs_handle bt_phone_vfs_handle;
#define pfs      (&bt_phone_vfs_handle)


static u8 headcheck(u8 *buf)
{
    int sync_word = buf[0] | ((buf[1] & 0x0f) << 8);
    return (sync_word == 0x801) && (buf[2] == 0xAD);
}

static const u8 msbc_mute_data[] = {
    0xAD, 0x00, 0x00, 0xC5, 0x00, 0x00, 0x00, 0x00, 0x77, 0x6D, 0xB6, 0xDD, 0xDB, 0x6D, 0xB7, 0x76,
    0xDB, 0x6D, 0xDD, 0xB6, 0xDB, 0x77, 0x6D, 0xB6, 0xDD, 0xDB, 0x6D, 0xB7, 0x76, 0xDB, 0x6D, 0xDD,
    0xB6, 0xDB, 0x77, 0x6D, 0xB6, 0xDD, 0xDB, 0x6D, 0xB7, 0x76, 0xDB, 0x6D, 0xDD, 0xB6, 0xDB, 0x77,
    0x6D, 0xB6, 0xDD, 0xDB, 0x6D, 0xB7, 0x76, 0xDB, 0x6C, 0x00,
};

static const u8 msbc_err_data[] = {
    0x55, 0x55, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA,
    0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA,
    0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA,
    0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA,
};

static void phone_stream_free(void)
{
    if (pfs->p_addr) {
        lmp_private_free_esco_packet(pfs->p_addr);
        pfs->p_addr = NULL;
        pfs->p_pos = 0;
        pfs->p_len = 0;
    }
}

static int bt_phone_file_read(void *priv, void *buf, u32 len)
{
    u32 r_len = 0;
    u32 offset = 0;
    u32 hash = 0;

    do {
        if (!pfs->lmp_open) {
            log_info("lmp file close");
            return 0;
        }
        if (!pfs->p_addr) {
            if (pfs->mute) {
                //不拿数据包
                memcpy((u8 *)buf, msbc_mute_data, len);
                return len;
            } else {
                pfs->p_addr = (u8 *)lmp_private_get_esco_packet(&pfs->p_len, &hash);
                if (pfs->p_addr) {
                    if (((u8 *)pfs->p_addr)[0] == 0x55 && ((u8 *)pfs->p_addr)[1] == 0x55 && ((u8 *)pfs->p_addr)[2] == 0xAA && ((u8 *)pfs->p_addr)[3] == 0xAA) {
                        phone_stream_free();
                        if (offset) {
                            pfs->offset = offset;
                            memcpy((u8 *)pfs->buffer, buf, pfs->frame_len);
                        }
                        //错包返回-2
                        return -2;
                    }
                } else {
                    if (!pfs->lmp_open) {
                        log_info("lmp file close");
                        return 0;
                    }
                    if (offset) {
                        pfs->offset = offset;
                        memcpy((u8 *)pfs->buffer, buf, pfs->frame_len);
                    }
                    //没数据返回-1
                    return -1;
                }
            }
        }

        if (pfs->frame_offset == 0) {
            if (pfs->format == BT_AUDIO_FORMAT_MSBC) {
                u32 head_offset = 0;
                u8 *ptr = (u8 *)pfs->p_addr + pfs->p_pos;
                int check_len = pfs->p_len - pfs->p_pos;
                while (head_offset < check_len) {
                    if (ptr[head_offset] == 0xAD) {
                        if (head_offset >= 2) {
                            if (!headcheck(ptr + head_offset - 2)) {
                                head_offset++;
                                continue;
                            }
                        }
                        break;
                    }
                    head_offset++;
                }

                if (head_offset >= pfs->frame_len + 2) {
                    phone_stream_free();
                    continue;
                }

                pfs->p_pos += head_offset;
            } else if (pfs->format == BT_AUDIO_FORMAT_CVSD) {
                pfs->frame_len = pfs->p_len;
            }
        }

        r_len = pfs->frame_len - pfs->frame_offset;

        if (r_len > (len - offset)) {
            r_len = len - offset;
        }

        if (r_len > (pfs->p_len - pfs->p_pos)) {
            r_len = pfs->p_len - pfs->p_pos;
        }

        if (pfs->offset) {
            memcpy((u8 *)buf, (u8 *)pfs->buffer, pfs->frame_len);
            offset = pfs->offset;
            pfs->offset = 0;
        }
        memcpy((u8 *)buf + offset, (u8 *)pfs->p_addr + pfs->p_pos, r_len);

        offset += r_len;
        pfs->p_pos += r_len;
        pfs->frame_offset += r_len;
        if (pfs->frame_offset >= pfs->frame_len) {
            pfs->frame_offset = 0;
        }

        if (pfs->p_pos >= pfs->p_len) {
            phone_stream_free();
        }
    } while (offset < len);

    return offset;
}

static int bt_phone_file_write(void *priv, void *buf, u32 len)
{
    if (!pfs->lmp_open) {
        return 0;
    }
    if (lmp_private_get_tx_remain_buffer() >= len + 28) {
        lmp_private_send_esco_packet(NULL, buf, len);
    }
    return len;
}

static int bt_phone_file_seek(void *priv, u32 offset, int orig)
{
    return 0;
}

static int bt_phone_file_len(void *priv)
{
    return -1;
}

static const struct audio_vfs_ops bt_phone_audio_dec_vfs_ops = {
    .fread = bt_phone_file_read,
    .fwrite = bt_phone_file_write,
    .fseek = bt_phone_file_seek,
    .flen  = bt_phone_file_len,
};


static void phone_call_dec_event_handler(void *priv, int argc, int *argv)
{
    switch (argv[0]) {
    /* case AUDIO_SERVER_EVENT_ERR: */
    case AUDIO_SERVER_EVENT_END:
        phone_call_end();
        break;
    default:
        break;
    }
}

static void *phone_decode_start(int format, u8 volume)
{
    union audio_req req = {0};

    pfs->audio_dec = server_open("audio_server", "dec");
    if (!pfs->audio_dec) {
        return NULL;
    }

    server_register_event_handler(pfs->audio_dec, NULL, phone_call_dec_event_handler);

    pfs->format = format;
    pfs->frame_offset = 0;

    if (format == BT_AUDIO_FORMAT_MSBC) {
        req.dec.dec_type = "msbc";
        req.dec.sample_rate = 16000;
        pfs->frame_len = MSBC_FRAME_LEN;
        pfs->mute = 0;
        pfs->offset = 0;
        pfs->buffer = zalloc(MSBC_FRAME_LEN);
        ASSERT(pfs->buffer, "buffer malloc fail");
    } else if (format == BT_AUDIO_FORMAT_CVSD) {
        req.dec.dec_type = "cvsd";
        req.dec.sample_rate = 8000;
    }

    req.dec.cmd             = AUDIO_DEC_OPEN;
    req.dec.volume          = volume ? volume : bt_audio_volume_get();
    req.dec.output_buf      = NULL;
    req.dec.output_buf_len  = 1024 * 4;
    req.dec.channel         = 2;
    req.dec.priority        = 1;
    req.dec.vfs_ops         = &bt_phone_audio_dec_vfs_ops;
#if defined CONFIG_AUDIO_DEC_PLAY_SOURCE
    req.dec.sample_source   = CONFIG_AUDIO_DEC_PLAY_SOURCE;
#else
    req.dec.sample_source   = "dac";
#endif

    server_request(pfs->audio_dec, AUDIO_REQ_DEC, &req);

    req.dec.cmd = AUDIO_DEC_START;
    server_request(pfs->audio_dec, AUDIO_REQ_DEC, &req);

    return pfs->audio_dec;
}

static void phone_decode_close(void)
{
    union audio_req req = {0};

    if (!pfs->audio_dec) {
        return;
    }

    req.dec.cmd = AUDIO_DEC_STOP;
    server_request(pfs->audio_dec, AUDIO_REQ_DEC, &req);

    server_close(pfs->audio_dec);

    phone_stream_free();

    pfs->offset = 0;
    if (pfs->buffer) {
        free(pfs->buffer);
        pfs->buffer = NULL;
    }
    pfs->audio_dec = NULL;
}

#if AEC_MIX_DATA_TO_SD
void aec_mix_data_to_sd()
{
    u8 data[MIX_DATA_LEN];
    while (1) {
        if (pfs->fd) {
            os_sem_pend(&pfs->w_sem, 0);
            cbuf_read(&pfs->save_cbuf, data, MIX_DATA_LEN);
            fwrite(data, MIX_DATA_LEN, 1, pfs->fd);
        } else {
            break;
        }
    }
}

void aec_mix_data_set_cb(s16 *data, int step)
{
    if (pfs->fd) {
        if (step == 1) { // !ch_data_exchange
            for (u32 i = 0; i < READSIZE; ++i) {
                pfs->cache[3 * i] = data[2 * i];
                pfs->cache[3 * i + 1] = data[2 * i + 1];
            }
        } else if (step == 2) { //ch_data_exchange
            for (u32 i = 0; i < READSIZE; ++i) {
                pfs->cache[3 * i] = data[2 * i + 1];
                pfs->cache[3 * i + 1] = data[2 * i];
            }
        }


        if (step == 3) { //aec_data
            for (u32 i = 0; i < READSIZE; ++i) {
                pfs->cache[3 * i + 2] = data[i];
            }

            if (0 == cbuf_write(&pfs->save_cbuf, pfs->cache, MIX_DATA_LEN)) {
                cbuf_clear(&pfs->save_cbuf);
            }

            memset(pfs->cache, 0, sizeof(pfs->cache));
            os_sem_set(&pfs->w_sem, 0);
            os_sem_post(&pfs->w_sem);

        }
    }

}

void aec_soft_mix_data_set_cb(s16 *data, int step)
{
    if (pfs->fd) {
        // mic data
        if (step == 1) {
            for (u32 i = 0; i < READSIZE; ++i) {
                pfs->cache[3 * i] = data[i];
            }
        }

        //dac data
        if (step == 2) {
            for (u32 i = 0; i < READSIZE; ++i) {
                pfs->cache[3 * i + 1] = data[i];
            }
        }

        //aec_data
        if (step == 3) {
            for (u32 i = 0; i < READSIZE; ++i) {
                pfs->cache[3 * i + 2] = data[i];
            }

            if (0 == cbuf_write(&pfs->save_cbuf, pfs->cache, MIX_DATA_LEN)) {
                cbuf_clear(&pfs->save_cbuf);
            }

            memset(pfs->cache, 0, sizeof(pfs->cache));
            os_sem_set(&pfs->w_sem, 0);
            os_sem_post(&pfs->w_sem);

        }
    }

}
#endif

static int phone_speak_start(int format, int packet_len)
{
    int err = 0;
    union audio_req req = {0};

    pfs->audio_enc = server_open("audio_server", "enc");
    if (!pfs->audio_enc) {
        return -1;
    }

#if AEC_MIX_DATA_TO_SD
    pfs->fd = fopen("storage/sd0/C/aec.pcm", "w+");
    os_sem_create(&pfs->w_sem, 0);
    pfs->cache_buf = malloc(1024 * 8);
    if (pfs->cache_buf == NULL) {
        return -1;
    }
    cbuf_init(&pfs->save_cbuf, pfs->cache_buf, 1024 * 8);
    thread_fork("aec_mix_data_to_sd", 4, 8 * 1024, 0, 0, aec_mix_data_to_sd, NULL);
#endif

    req.enc.cmd = AUDIO_ENC_OPEN;
    req.enc.channel = 1;
    req.enc.volume = 100;
    req.enc.output_buf = NULL;
#if CONFIG_AUDIO_ENC_SAMPLE_SOURCE == AUDIO_ENC_SAMPLE_SOURCE_PLNK0
    req.enc.sample_source = "plnk0";
#elif CONFIG_AUDIO_ENC_SAMPLE_SOURCE == AUDIO_ENC_SAMPLE_SOURCE_PLNK1
    req.enc.sample_source = "plnk1";
#elif CONFIG_AUDIO_ENC_SAMPLE_SOURCE == AUDIO_ENC_SAMPLE_SOURCE_IIS0
    req.enc.sample_source = "iis0";
#elif CONFIG_AUDIO_ENC_SAMPLE_SOURCE == AUDIO_ENC_SAMPLE_SOURCE_IIS1
    req.enc.sample_source = "iis1";
#else
    req.enc.sample_source = "mic";
#endif
    req.enc.vfs_ops = &bt_phone_audio_dec_vfs_ops;
#ifdef CONFIG_ALL_ADC_CHANNEL_OPEN_ENABLE
    req.enc.channel_bit_map = BIT(CONFIG_PHONE_CALL_ADC_CHANNEL);
#endif

    if (format == BT_AUDIO_FORMAT_MSBC) {
        req.enc.format = "msbc";
        req.enc.sample_rate = 16000;
        req.enc.output_buf_len = 512;
    } else if (format == BT_AUDIO_FORMAT_CVSD) {
        req.enc.format = "cvsd";
        req.enc.sample_rate = 8000;
        req.enc.frame_size = packet_len * 2;
        req.enc.output_buf_len = packet_len * 2 * 10;
    }

#if defined CONFIG_AEC_ENC_ENABLE && !defined CONFIG_FPGA_ENABLE

#define AEC_EN              BIT(0)
#define NLP_EN              BIT(1)
#define ANS_EN              BIT(2)

    /*aec module enable bit define*/
#define AEC_MODE_ADVANCE	(AEC_EN | NLP_EN | ANS_EN)
#define AEC_MODE_REDUCE		(NLP_EN | ANS_EN)
#define AEC_MODE_SIMPLEX	(ANS_EN)

    struct aec_s_attr aec_param = {0};
    aec_param.EnableBit = AEC_MODE_ADVANCE;
    /* aec_param.agc_en = 1; */
    /* aec_param.output_way = 1; */
    req.enc.aec_attr = &aec_param;
    req.enc.aec_enable = 1;

    extern void get_cfg_file_aec_config(struct aec_s_attr * aec_param);
    get_cfg_file_aec_config(&aec_param);

#if 0
    aec_param.ANS_NoiseLevel =	2.2e3f;	//初始噪声水平,用来加速降噪收敛,跟 mic 信号的信噪比有关。 Mic 信号信噪比高， 该值可以小一点， 反之则需要稍微大一点。default: 2.2e3f(0 ~ 32767)
#endif

    if (aec_param.EnableBit == 0) {
        req.enc.aec_enable = 0;
        req.enc.aec_attr = NULL;
    }
    if (aec_param.EnableBit != AEC_MODE_ADVANCE) {
        aec_param.output_way = 0;
    }

#if defined CONFIG_ALL_ADC_CHANNEL_OPEN_ENABLE && defined CONFIG_AISP_LINEIN_ADC_CHANNEL && defined CONFIG_AEC_LINEIN_CHANNEL_ENABLE
    if (req.enc.aec_enable) {
        aec_param.output_way = 1;	 //1:使用硬件回采 0:使用软件回采
        req.enc.channel_bit_map |= BIT(CONFIG_AISP_LINEIN_ADC_CHANNEL);	 //配置回采硬件通道
        if (CONFIG_AISP_LINEIN_ADC_CHANNEL < CONFIG_PHONE_CALL_ADC_CHANNEL) {
            req.enc.ch_data_exchange = 1;	 //如果回采通道使用的硬件channel比MIC通道使用的硬件channel靠前的话处理数据时需要交换一下顺序
        }
    }
#endif

    if (req.enc.sample_rate == 16000) {
        aec_param.wideband = 1;
        aec_param.hw_delay_offset = 50;
    } else {
        aec_param.wideband = 0;
        aec_param.hw_delay_offset = 75;
    }

#if CONFIG_AEC_SIMPLEX_ENABLE
#define AEC_SIMPLEX_TAIL 15 /*单工连续清0的帧数*/
    /*远端数据大于CONST_AEC_SIMPLEX_THR,即清零近端数据越小，回音限制得越好，同时也就越容易卡*/
#define AEC_SIMPLEX_THR		100000	/*default:260000*/

    aec_param.wn_en = 1;
    aec_param.simplex = 1;
    aec_param.dly_est = 1;
    aec_param.wn_gain = 331;
    aec_param.dst_delay = 50;
    aec_param.EnableBit = AEC_MODE_SIMPLEX;
    aec_param.SimplexTail = req.enc.sample_rate == 8000 ? AEC_SIMPLEX_TAIL / 2 : AEC_SIMPLEX_TAIL;
    aec_param.SimplexThr = AEC_SIMPLEX_THR;
#endif/*TCFG_AEC_SIMPLEX*/

#endif

    err = server_request(pfs->audio_enc, AUDIO_REQ_ENC, &req);

#if defined CONFIG_AEC_ENC_ENABLE && !defined CONFIG_FPGA_ENABLE
    if (aec_param.output_way) {
#ifdef CONFIG_ALL_ADC_CHANNEL_OPEN_ENABLE
        extern void adc_multiplex_set_gain(const char *source, u8 channel_bit_map, u8 gain);
        adc_multiplex_set_gain("mic", BIT(CONFIG_AISP_LINEIN_ADC_CHANNEL), CONFIG_AISP_LINEIN_ADC_GAIN * 2);
#endif
    }
#endif

    return err;
}

static int phone_speak_close(void)
{
    union audio_req req = {0};

    if (pfs->audio_enc) {
        req.enc.cmd = AUDIO_ENC_STOP;
        server_request(pfs->audio_enc, AUDIO_REQ_ENC, &req);
        server_close(pfs->audio_enc);
        pfs->audio_enc = NULL;

#if AEC_MIX_DATA_TO_SD
        if (pfs->fd) {
            fclose(pfs->fd);
            pfs->fd = NULL;
        }

        if (pfs->cache_buf) {
            free(pfs->cache_buf);
            pfs->cache_buf = NULL;
        }

        os_sem_del(&pfs->w_sem, OS_DEL_ALWAYS);
#endif
    }

    return 0;
}

void *phone_call_begin(void *priv, u8 volume)
{
    int err = 0;
    u32 esco_param = *(u32 *)priv;
    int esco_len = esco_param >> 16;
    int codec_type = esco_param & 0x000000ff;

    if (codec_type == 3) {
        log_info(">>sco_format:msbc");
        codec_type = BT_AUDIO_FORMAT_MSBC;
    } else if (codec_type == 2) {
        log_info(">>sco_format:cvsd");
        codec_type = BT_AUDIO_FORMAT_CVSD;
    } else {
        log_error("sco_format:error->please check %d", codec_type);
        return NULL;
    }

#ifdef CONFIG_WIFI_ENABLE
    switch_rf_coexistence_config_table(6);
    /* JL_WL->WL_CON0 &= ~BIT(1); //bt_en & wf_en */
#endif

    pfs->lmp_open = 1;

    err = phone_speak_start(codec_type, esco_len);
    if (err) {
        goto __err;
    }

    return phone_decode_start(codec_type, volume);

__err:
    phone_call_end();
    return NULL;
}

void phone_call_end(void)
{
    pfs->lmp_open = 0;
    phone_speak_close();
    phone_decode_close();
#ifdef CONFIG_WIFI_ENABLE
    /* JL_WL->WL_CON0 |= BIT(1); //bt_en & wf_en */
    switch_rf_coexistence_config_table(0);
#endif
}

#endif

#endif
