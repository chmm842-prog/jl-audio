#include "server/server_core.h"
#include "server/audio_server.h"
#include "prompt_player.h"
#include "app_config.h"
#include "btstack/avctp_user.h"
#include "btstack/le/ble_api.h"
#include "btstack/btstack_task.h"
#include "btctrler/btctrler_task.h"
#include "btcontroller_modules.h"
#include "bt_common.h"
#include "a2dp_media_codec.h"
#include "btstack/bluetooth.h"
#include "btstack/btstack_error.h"
#include "event/bt_event.h"
#include "bt_manager.h"
#include "bt_audio.h"
#include "app_power_manage.h"
#include "syscfg/syscfg_id.h"
#include "wifi/wifi_connect.h"
#include "asm/rf_coexistence_config.h"

#if RCSP_MODE
#include "soundbox.h"
#endif

#ifdef CONFIG_NET_ENABLE
#include "wbcp.h"
#endif

#ifdef CONFIG_BT_ENABLE

#define LOG_TAG_CONST        BT
#define LOG_TAG             "[BT]"
#define LOG_ERROR_ENABLE
#define LOG_DEBUG_ENABLE
#define LOG_INFO_ENABLE
#define LOG_DUMP_ENABLE
#define LOG_CLI_ENABLE
#include "debug.h"

#define TIMEOUT_CONN_TIME         30 //超时断开之后回连的时间s
#define POWERON_AUTO_CONN_TIME    18  //开机去回连的时间,要取6的倍数
#define BT_INBAND_RINGTONE        1   //是否支持电话铃声内置播放，1-支持，0-不支持

extern u8 get_esco_coder_busy_flag(void);
extern void bredr_set_dut_enble(u8 en, u8 phone);
extern void get_remote_device_info_from_vm(void);
extern bool get_esco_busy_flag(void);
extern void bredr_close_all_scan(void);
extern int lmp_private_esco_suspend_resume(int flag);
extern void __set_a2dp_auto_play_flag(u8 auto_en);
extern void __set_simple_pair_flag(bool flag);
extern void low_power_hw_unsleep_lock(void);
extern void low_power_hw_unsleep_unlock(void);
extern void wl_set_beaconlosttime(int sec);

struct app_bt_opr {
    //phone
    u8 phone_ring_flag: 1;
    u8 phone_num_flag: 1;
    u8 phone_income_flag: 1;
    u8 phone_call_dec_begin: 1;
    u8 phone_con_sync_num_ring: 1;
    u8 phone_con_sync_ring: 1;
    u8 media_play_flag : 1;
    u8 call_flag : 1;	// 1-由于蓝牙打电话命令切回蓝牙模式
    u8 exit_flag : 1;	// 1-可以退出蓝牙标志
    u8 enable    : 1;
    u8 mute      : 1;
    u8 local_mute : 1;
    u8 media_type : 2;

    u8 siri_stu;		// ios siri
    u8 call_volume;
    u8 media_volume;
    u8 inband_ringtone;
    u8 last_call_type;
    u8 ai_focus_active;
    u8 ai_pause_active;
    u8 ai_resume_pending;
    u8 ai_reconnect_pending;
    u8 ai_local_dec_paused;
    u8 ai_a2dp_drain_active;
    u8 auto_connection_addr[6];
    u8 income_phone_num[30];
    u8 income_phone_len;
    u16 phone_timer_id;
    u16 poweroff_timer_id;
    u16 a2dp_drop_frame_timer;
    u16 auto_connection_timer;
    u16 sniff_timer;
    u16 auto_stop_page_scan_timer;
    u16 get_music_player_timer;
    u16 ai_resume_timer;
    int auto_connection_counter;
    void *dec_server;
};

static struct app_bt_opr app_bt_hdl = {
    .media_volume = CONFIG_AUDIO_DEFAULT_VOLUME,
    .call_volume = CONFIG_AUDIO_DEFAULT_VOLUME,
};
#define __this 	(&app_bt_hdl)

u8 bt_audio_volume_get(void)
{
    return __this->media_volume;
}

void bt_audio_volume_set(u8 volume)
{
    __this->media_volume = volume > 100 ? 100 : volume;
}

#define SBC_FILTER_TIME_MS			2000	//后台音频过滤时间ms
#define SBC_ZERO_TIME_MS			500		//静音多长时间认为已经退出
#define NO_SBC_TIME_MS				100		//无音频时间ms

/*开关可发现可连接的函数接口*/
static void bt_wait_phone_connect_control(u8 enable)
{
    if (!__this->enable && enable) {
        return;
    }

    if (enable) {
        log_info("is_1t2_connection:%d \t total_conn_dev:%d", is_1t2_connection(), get_total_connect_dev());
        if (is_1t2_connection()) {
            /*达到最大连接数，可发现(0)可连接(0)*/
            user_send_cmd_prepare(USER_CTRL_WRITE_SCAN_DISABLE, 0, NULL);
            user_send_cmd_prepare(USER_CTRL_WRITE_CONN_DISABLE, 0, NULL);
        } else {
            if (get_total_connect_dev() == 1) {
                /*支持连接2台，只连接一台的情况下，可发现(0)可连接(1)*/
                user_send_cmd_prepare(USER_CTRL_WRITE_SCAN_DISABLE, 0, NULL);
                user_send_cmd_prepare(USER_CTRL_WRITE_CONN_ENABLE, 0, NULL);
            } else {
                /*可发现(1)可连接(1)*/
                user_send_cmd_prepare(USER_CTRL_WRITE_SCAN_ENABLE, 0, NULL);
                user_send_cmd_prepare(USER_CTRL_WRITE_CONN_ENABLE, 0, NULL);
            }
        }
    } else {
        user_send_cmd_prepare(USER_CTRL_WRITE_SCAN_DISABLE, 0, NULL);
        user_send_cmd_prepare(USER_CTRL_WRITE_CONN_DISABLE, 0, NULL);
    }
}

static void bt_init_ok_search_index(void)
{
    if (!__this->auto_connection_counter && get_current_poweron_memory_search_index(__this->auto_connection_addr)) {
        log_info("bt_wait_connect_and_phone_connect_switch");
        clear_current_poweron_memory_search_index(1);
#if (TCFG_BD_NUM == 2)
        clear_current_poweron_memory_search_index(1);
#endif
        __this->auto_connection_counter = POWERON_AUTO_CONN_TIME * 1000; //8000ms
    }
}

static int bt_wait_connect_and_phone_connect_switch(void *p)
{
    int ret = 0;
    int timeout = 0;

    log_info("connect_switch: %d, %d", (int)p, __this->auto_connection_counter);

    if (!__this->enable) {
        return 0;
    }

    __this->auto_connection_timer = 0;

    if (__this->auto_connection_counter <= 0) {
        __this->auto_connection_counter = 0;
        user_send_cmd_prepare(USER_CTRL_PAGE_CANCEL, 0, NULL);

        if (get_current_poweron_memory_search_index(NULL)) {
            bt_init_ok_search_index();
            return bt_wait_connect_and_phone_connect_switch(0);
        } else {
            bt_wait_phone_connect_control(1);
            return 0;
        }
    }
    /* log_info(">>>phone_connect_switch=%d",__this->auto_connection_counter ); */
    if (!p) {
        if (__this->auto_connection_counter) {
            timeout = 4000;
            bt_wait_phone_connect_control(0);
            switch_rf_coexistence_config_table(7);
            user_send_cmd_prepare(USER_CTRL_START_CONNEC_VIA_ADDR, 6, __this->auto_connection_addr);
            ret = 1;
        }
    } else {
        timeout = 2000;
        user_send_cmd_prepare(USER_CTRL_PAGE_CANCEL, 0, NULL);
        bt_wait_phone_connect_control(1);
        switch_rf_coexistence_config_table(0);
    }

    if (__this->auto_connection_counter) {
        __this->auto_connection_counter -= timeout;
        log_info("do=%d", __this->auto_connection_counter);
    }

    __this->auto_connection_timer = sys_timeout_add((void *)(!(int)p),
                                    (void (*)(void *))bt_wait_connect_and_phone_connect_switch, timeout);

    return ret;
}

#define SYS_BT_EVENT_TYPE_DECODE_STATUS (('D' << 24) | ('E' << 16) | ('C' << 8) | '\0')
#define BT_MUSIC_DEC_EVENT_VOL_SET	0x01
#define BT_MUSIC_DEC_EVENT_MUTE_SET	0x02
#define BT_MUSIC_DEC_EVENT_LOCAL_VOL_SET 0x03
#define BT_MUSIC_DEC_EVENT_LOCAL_MUTE_SET 0x04
#define BT_MUSIC_AI_RESUME_DELAY_MS 1000
#define BT_MUSIC_AI_A2DP_DRAIN_INTERVAL_MS 50
#define BT_MUSIC_AI_A2DP_DRAIN_MAX_PACKETS 32

static void bt_music_player_time_timer_deal(u8 en);
static void bt_music_ai_resume_timeout(void *priv);

static int bt_music_a2dp_drop_packets(int keep_last, int max_packets)
{
    int len;
    int drop_num;
    int dropped = 0;
    u8 *frame;
    int num = a2dp_media_get_packet_num();

    drop_num = num - keep_last;
    if (drop_num <= 0) {
        return 0;
    }
    if (drop_num > max_packets) {
        drop_num = max_packets;
    }

    for (int i = 0; i < drop_num; i++) {
        len = a2dp_media_get_packet(&frame);
        if (len <= 0) {
            break;
        }
        a2dp_media_free_packet(frame);
        dropped++;
    }

    return dropped;
}

static void bt_music_ai_a2dp_drain(void *priv)
{
    (void)priv;

    if (!__this->ai_focus_active) {
        return;
    }

    bt_music_a2dp_drop_packets(0, BT_MUSIC_AI_A2DP_DRAIN_MAX_PACKETS);
}

static void bt_music_ai_a2dp_drain_start(void)
{
    if (__this->a2dp_drop_frame_timer) {
        sys_timeout_del(__this->a2dp_drop_frame_timer);
        __this->a2dp_drop_frame_timer = 0;
    }

    __this->ai_a2dp_drain_active = 1;
    __this->a2dp_drop_frame_timer = sys_timer_add(NULL,
                                                  bt_music_ai_a2dp_drain,
                                                  BT_MUSIC_AI_A2DP_DRAIN_INTERVAL_MS);
    log_info("[AI_FOCUS] A2DP drain start: timer=%d", __this->a2dp_drop_frame_timer);
}

static void bt_music_ai_a2dp_drain_stop(u8 drop_remain)
{
    if (__this->ai_a2dp_drain_active && __this->a2dp_drop_frame_timer) {
        sys_timeout_del(__this->a2dp_drop_frame_timer);
        __this->a2dp_drop_frame_timer = 0;
    }
    __this->ai_a2dp_drain_active = 0;

    if (drop_remain) {
        bt_music_a2dp_drop_packets(0, BT_MUSIC_AI_A2DP_DRAIN_MAX_PACKETS);
    }
}

static void bt_set_music_device_volume(int volume)
{
    struct bt_event evt = {0};
    if (volume == 0xff) {
        return;
    }
    volume = volume * 100 / 127;
    log_info("bt music set volume : %d", volume);
    bt_audio_volume_set(volume);
    evt.event = BT_MUSIC_DEC_EVENT_VOL_SET;
    evt.value = volume;
    bt_event_notify(BT_EVENT_FROM_USER, &evt);
}

void bt_music_set_mute_status(u8 mute)
{
    struct bt_event evt = {0};
    evt.event = BT_MUSIC_DEC_EVENT_MUTE_SET;
    evt.value = mute;
    bt_event_notify(BT_EVENT_FROM_USER, &evt);
}

void bt_music_local_volume_set(u8 volume)
{
    struct bt_event evt = {0};

    evt.event = BT_MUSIC_DEC_EVENT_LOCAL_VOL_SET;
    evt.value = volume;
    bt_event_notify(BT_EVENT_FROM_USER, &evt);
}

void bt_music_local_mute_set(u8 mute)
{
    struct bt_event evt = {0};

    __this->local_mute = mute ? 1 : 0;
    __this->mute = mute ? 1 : 0;
    evt.event = BT_MUSIC_DEC_EVENT_LOCAL_MUTE_SET;
    evt.value = mute;
    bt_event_notify(BT_EVENT_FROM_USER, &evt);
}

static void bt_music_ai_resume_cancel(void)
{
    if (__this->ai_resume_timer) {
        sys_timeout_del(__this->ai_resume_timer);
        __this->ai_resume_timer = 0;
    }
}

static void bt_music_ai_local_dec_pause(void)
{
    int ret;
    union audio_req req = {0};

    if (!__this->dec_server || !__this->media_play_flag || __this->ai_local_dec_paused) {
        return;
    }

    req.dec.cmd = AUDIO_DEC_PAUSE;
    ret = server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
    if (!ret) {
        __this->ai_local_dec_paused = 1;
    }
    log_info("[AI_FOCUS] local A2DP decoder pause: ret=%d", ret);
}

static void bt_music_ai_local_dec_resume(void)
{
    int ret;
    union audio_req req = {0};

    if (!__this->ai_local_dec_paused) {
        return;
    }

    __this->ai_local_dec_paused = 0;
    if (!__this->dec_server || !__this->media_play_flag) {
        return;
    }

    req.dec.cmd = AUDIO_DEC_START;
    ret = server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
    log_info("[AI_FOCUS] local A2DP decoder resume: ret=%d", ret);
}

static int bt_music_ai_pause_stream(void)
{
    bt_music_ai_resume_cancel();

    if (!__this->ai_focus_active || __this->ai_pause_active ||
        __this->call_flag || __this->phone_ring_flag) {
        return 0;
    }

    __this->ai_pause_active = 1;
    __this->ai_resume_pending = 0;
    bt_music_local_mute_set(1);
    log_info("[AI_FOCUS] local mute bt music: media=%d", __this->media_play_flag);
    return 1;
}

static void bt_music_ai_reject_a2dp_start(int media_type)
{
    __this->media_type = media_type;
    __this->ai_pause_active = 1;
    __this->ai_resume_pending = 0;
    bt_music_local_mute_set(1);

    if (__this->a2dp_drop_frame_timer) {
        sys_timeout_del(__this->a2dp_drop_frame_timer);
        __this->a2dp_drop_frame_timer = 0;
    }
    __this->ai_a2dp_drain_active = 0;
    bt_music_player_time_timer_deal(0);

    log_info("[AI_FOCUS] local mute A2DP start during focus: type=%d", media_type);
}

int bt_music_ai_pause(void)
{
    __this->ai_focus_active = 1;
    return bt_music_ai_pause_stream();
}

void bt_music_ai_resume(void)
{
    if (!__this->ai_focus_active && !__this->ai_pause_active) {
        return;
    }

    __this->ai_focus_active = 0;
    bt_music_ai_resume_cancel();
    bt_music_ai_a2dp_drain_stop(0);

    if (__this->ai_reconnect_pending) {
        __this->ai_reconnect_pending = 0;
        __this->ai_pause_active = 0;
        bt_music_local_mute_set(0);
        log_info("[AI_FOCUS] reconnect delayed until focus release");
        bt_wait_connect_and_phone_connect_switch(0);
        return;
    }

    __this->ai_pause_active = 0;
    __this->ai_resume_pending = 0;
    bt_music_local_mute_set(0);
    bt_music_ai_local_dec_resume();
    log_info("[AI_FOCUS] local mute cleared");
}

static void bt_music_ai_resume_timeout(void *priv)
{
    (void)priv;

    __this->ai_resume_timer = 0;
    if (!__this->ai_resume_pending) {
        return;
    }

    __this->ai_resume_pending = 0;
    user_send_cmd_prepare(USER_CTRL_A2DP_CMD_START, 0, NULL);
    log_info("[AI_FOCUS] A2DP start sent");
}

int check_a2dp_media_if_mute(void)
{
    return __this->mute;
}

int check_a2dp_media_if_local_mute(void)
{
    return __this->local_mute;
}

/*----------------------------------------------------------------------------*/
/**@brief    蓝牙电话本获取回调函数
   @param
   @return
   @note
*/
/*----------------------------------------------------------------------------*/
void phonebook_packet_handler(u8 type, const u8 *name, const u8 *number, const u8 *date)
{
    static u16 number_cnt = 0;
    log_debug("NO.%d:", number_cnt);
    number_cnt++;
    log_debug("type:%d ", type);
    if (type == 0xff) {
        number_cnt = 0;
    }
    if (name) {
        log_debug(" NAME:%s  ", name);
    }
    if (number) {
        log_debug("number:%s  ", number);
    }
    if (date) {
        log_debug("date:%s ", date);
    }
    /* putchar('\n'); */
}

static void music_player_time_deal(void *priv)
{
    if (BT_STATUS_PLAYING_MUSIC == get_bt_connect_status()) {
        user_send_cmd_prepare(USER_CTRL_AVCTP_OPID_GET_PLAY_TIME, 0, NULL);
    }
}

static void bt_music_player_time_timer_deal(u8 en)
{
    if (en) {
        if (__this->get_music_player_timer == 0) {
            __this->get_music_player_timer = sys_timer_add(NULL, music_player_time_deal, 800);
        }
    } else {
        if (__this->get_music_player_timer) {
            sys_timer_del(__this->get_music_player_timer);
            __this->get_music_player_timer = 0;
        }
    }
}

static int phone_get_device_vol(void)
{
    log_info("bt music get volume");
    return bt_audio_volume_get() * 127 / 100;
}

static void phone_sync_vol(u8 volume)
{
    volume = (u16)volume * 15 / 100;
    user_send_cmd_prepare(USER_CTRL_HFP_CALL_SET_VOLUME, 1, &volume);
}

static void bt_read_remote_name(u8 status, u8 *addr, u8 *name)
{
    if (status) {
        log_error("remote_name fail ");
    } else {
        log_info("remote_name : %s ", name);
    }

    put_buf(addr, 6);

}

static int bt_get_battery_value()
{
    //取消默认蓝牙定时发送电量给手机，需要更新电量给手机使用USER_CTRL_HFP_CMD_UPDATE_BATTARY命令
    /*电量协议的是0-9个等级，请比例换算*/
    return sys_power_get_battery_persent() * 9 / 100;
}

static void bt_dut_api(u8 value)
{
    log_info("bt in dut");
    bredr_close_all_scan();
#if TCFG_USER_BLE_ENABLE && TRANS_DATA_EN
    bt_ble_adv_enable(0);
#endif
}

static void user_get_bt_music_info(u8 type, u32 time, u8 *info, u16 len)
{
    static u8 deal_type = 0;
    char buf[65] = {0};

    if (type != 0 && info == NULL) {
        return;
    }

    switch (type) {
    case 0:
        if (time) {
            u32 player_time_min = time / 1000 / 60;
            u32 player_time_sec = time / 1000 - (player_time_min * 60);
            log_debug("muisc time %d:%d->", player_time_min, player_time_sec);
        }
        break;
    case 1:
        if (len > 0) {
            memcpy(buf, info, len >= sizeof(buf) ? sizeof(buf) - 1 : len);
            log_debug("bt music title : %s", buf);
        }
        deal_type |= BIT(type);
        break;
    case 2:
        if (len > 0) {
            memcpy(buf, info, len >= sizeof(buf) ? sizeof(buf) - 1 : len);
            log_debug("bt music artist : %s", buf);
        }
        deal_type |= BIT(type);
        break;
    case 3:
        if (len > 0) {
            memcpy(buf, info, len >= sizeof(buf) ? sizeof(buf) - 1 : len);
            log_debug("bt music album : %s", buf);
        }
        deal_type |= BIT(type);
        break;
    case 4:
        memcpy(buf, info, 1);
        log_debug("bt music num : %d", atoi(buf));
        deal_type |= BIT(type);
        break;
    case 5:
        memcpy(buf, info, 1);
        log_debug("bt music total num : %d", atoi(buf));
        deal_type |= BIT(type);
        break;
    case 6:
        if (len > 0) {
            memcpy(buf, info, len >= sizeof(buf) ? sizeof(buf) - 1 : len);
            log_debug("bt music genre : %s", buf);
        }
        deal_type |= BIT(type);
        break;
    case 7:
        if (len > 8) {
            len = 8;
        }
        memcpy(buf, info, len);
        log_debug("bt music total time : %s ms", buf);
        deal_type |= BIT(type);
        deal_type = 0;
        break;
    default:
        break;
    }
}

static void bredr_handle_register(void)
{
#if USER_SUPPORT_PROFILE_SPP
    extern void user_spp_data_handler(u8 packet_type, u16 ch, u8 * packet, u16 size);
    spp_data_deal_handle_register(user_spp_data_handler);
#if APP_ONLINE_DEBUG
    extern void online_spp_init(void);
    online_spp_init();
#endif
#endif

#if BT_SUPPORT_MUSIC_VOL_SYNC
    ///蓝牙音乐和通话音量同步
    music_vol_change_handle_register(bt_set_music_device_volume, phone_get_device_vol);
#endif
#if BT_SUPPORT_DISPLAY_BAT
    ///电量显示获取电量的接口
    get_battery_value_register(bt_get_battery_value);   /*电量显示获取电量的接口*/
#endif
    ///被测试盒链接上进入快速测试回调
    /* bt_fast_test_handle_register(bt_fast_test_api); */

    ///样机进入dut被测试仪器链接上回调
    bt_dut_test_handle_register(bt_dut_api);

    ///获取远端设备蓝牙名字回调
    read_remote_name_handle_register(bt_read_remote_name);

    ////获取歌曲信息回调
    bt_music_info_handle_register(user_get_bt_music_info);

}

static void bt_function_select_init(void)
{
    /* __set_a2dp_auto_play_flag(1); */
    __set_user_ctrl_conn_num(TCFG_BD_NUM);
    __set_support_msbc_flag(1);
#if TCFG_BT_SUPPORT_AAC
    __set_support_aac_flag(1);
#endif
#if BT_SUPPORT_DISPLAY_BAT
    __bt_set_update_battery_time(60);
#else
    __bt_set_update_battery_time(0);
#endif
    __set_page_timeout_value(8000); /*回连搜索时间长度设置,可使用该函数注册使用，ms单位,u16*/
    __set_super_timeout_value(8000); /*回连时超时参数设置。ms单位。做主机有效*/

#if (TCFG_BD_NUM == 2)
    ////设置开机回链的设备个数
    __set_auto_conn_device_num(2);
#endif

    __set_simple_pair_flag(1); //是否打开简易配对功能，打开后不需要输入pincode
    ////设置蓝牙加密的level
    //io_capabilities ; /*0: Display only 1: Display YesNo 2: KeyboardOnly 3: NoInputNoOutput*/
    //authentication_requirements: 0:not protect  1 :protect
    __set_simple_pair_param(3, 0, 2);

    /* __set_disable_hfp_ag_flag(1); */

#if (USER_SUPPORT_PROFILE_PBAP==1)
    ////设置蓝牙设备类型
    __change_hci_class_type(BD_CLASS_CAR_AUDIO);
#endif

#if (TCFG_BT_SNIFF_ENABLE == 0)
    void lmp_set_sniff_disable(void);
    lmp_set_sniff_disable();
#endif

#if TCFG_USER_BLE_ENABLE
    u8 tmp_ble_addr[6];
    extern const u8 *bt_get_mac_addr(void);
    extern void lib_make_ble_address(u8 * ble_address, u8 * edr_address);
    extern int le_controller_set_mac(void *addr);//把地址强制转换成通用指针类型,方便传
#if (TCFG_BLE_DEMO_SELECT == DEF_BLE_DEMO_ADV)
    memcpy(tmp_ble_addr, (u8 *)bt_get_mac_addr(), 6);
#else
    lib_make_ble_address(tmp_ble_addr, (u8 *)bt_get_mac_addr());//地址存到变量tmp_ble_addr
#endif //
    le_controller_set_mac((void *)tmp_ble_addr);
    log_info("\n-----edr + ble 's address-----");
    put_buf((void *)bt_get_mac_addr(), 6);
    put_buf((void *)tmp_ble_addr, 6);
#endif
}

/*配置通话时前面丢掉的数据包包数*/
#define ESCO_DUMP_PACKET_ADJUST		1	/*配置使能*/
#define ESCO_DUMP_PACKET_DEFAULT	0
#define ESCO_DUMP_PACKET_CALL		120 /*0~0xFF*/

static u8 esco_dump_packet = ESCO_DUMP_PACKET_CALL;

#if ESCO_DUMP_PACKET_ADJUST
u8 get_esco_packet_dump(void)
{
    //log_info("esco_dump_packet:%d", esco_dump_packet);
    return esco_dump_packet;
}
#endif


#define  SNIFF_CNT_TIME               5/////<空闲5S之后进入sniff模式

#define SNIFF_MAX_INTERVALSLOT        800
#define SNIFF_MIN_INTERVALSLOT        100
#define SNIFF_ATTEMPT_SLOT            4
#define SNIFF_TIMEOUT_SLOT            1

static int exit_sniff_timer = 0;

static void bt_check_exit_sniff(void)
{
    sys_timeout_del(exit_sniff_timer);
    exit_sniff_timer = 0;
    user_send_cmd_prepare(USER_CTRL_ALL_SNIFF_EXIT, 0, NULL);
}

static void bt_check_enter_sniff(void *priv)
{
    struct sniff_ctrl_config_t sniff_ctrl_config;
    u8 addr[12];
    u8 conn_cnt = 0;
    u8 i = 0;
    /*putchar('H');*/
    conn_cnt = bt_api_enter_sniff_status_check(SNIFF_CNT_TIME, addr);

    ASSERT(conn_cnt <= 2);

    for (i = 0; i < conn_cnt; i++) {
        log_info("-----USER SEND SNIFF IN %d %d", i, conn_cnt);
        sniff_ctrl_config.sniff_max_interval = SNIFF_MAX_INTERVALSLOT;
        sniff_ctrl_config.sniff_mix_interval = SNIFF_MIN_INTERVALSLOT;
        sniff_ctrl_config.sniff_attemp = SNIFF_ATTEMPT_SLOT;
        sniff_ctrl_config.sniff_timeout  = SNIFF_TIMEOUT_SLOT;
        memcpy(sniff_ctrl_config.sniff_addr, addr + i * 6, 6);
        user_send_cmd_prepare(USER_CTRL_SNIFF_IN, sizeof(struct sniff_ctrl_config_t), (u8 *)&sniff_ctrl_config);
    }
}

static void sys_auto_sniff_controle(u8 enable, u8 *addr)
{
#if (TCFG_BT_SNIFF_ENABLE == 0)
    return;
#endif

    if (addr) {
        if (bt_api_conn_mode_check(enable, addr) == 0) {
            log_info("sniff ctr not change");
            return;
        }
    }

    if (enable) {
        if (get_total_connect_dev() == 0) {
            return;
        }

        if (addr) {
            log_info("sniff cmd timer init");
            user_cmd_timer_init();
        }

        if (__this->sniff_timer == 0) {
            log_info("check_sniff_enable");
            __this->sniff_timer = sys_timer_add(NULL, bt_check_enter_sniff, 1000);
        }
    } else {
        if (get_total_connect_dev() > 0) {
            return;
        }

        if (addr) {
            log_info("sniff cmd timer remove");
            remove_user_cmd_timer();
        }

        if (__this->sniff_timer) {
            log_info("check_sniff_disable");
            sys_timeout_del(__this->sniff_timer);
            __this->sniff_timer = 0;

            if (exit_sniff_timer == 0) {
                /* exit_sniff_timer = sys_timer_add(NULL, bt_check_exit_sniff, 5000); */
            }
        }
    }
}

static void phone_ring_play_timer(void *priv)
{
    prompt_player_play("ring.mp3");
    //通话铃声逻辑暂未处理
    __this->phone_timer_id = sys_timeout_add(NULL, phone_ring_play_timer, 1000);
}

static void phone_ring_play_start(void)
{
    if (get_call_status() == BT_CALL_HANGUP) {
        log_info("hangup,--phone ring play return");
        return;
    }
    /* check if support inband ringtone */
    if (!__this->inband_ringtone) {
        __this->phone_timer_id = sys_timeout_add(NULL, phone_ring_play_timer, 1000);
    }
}

static void sync_call_volume_timer(void *p)
{
    u8 call_volume = bt_audio_volume_get() * 15 / 100;
    user_send_cmd_prepare(USER_CTRL_HFP_CALL_SET_VOLUME, 1, &call_volume);
}

static void a2dp_audio_codec_open(void)
{
    if (__this->a2dp_drop_frame_timer) {
        sys_timeout_del(__this->a2dp_drop_frame_timer);
        __this->a2dp_drop_frame_timer = 0;
    }
    __this->ai_a2dp_drain_active = 0;
    if (!__this->dec_server) {
        __this->dec_server = earphone_a2dp_audio_codec_open(__this->media_type, __this->media_volume);//A2DP_CODEC_SBC);
        if (__this->dec_server) {
            __this->media_play_flag = 1;
        }
    }

    if (__this->ai_focus_active && __this->media_play_flag) {
        bt_music_local_mute_set(1);
    }

}

int get_a2dp_drop_frame_timer(void)
{
    return __this->a2dp_drop_frame_timer;
}

void bt_ble_module_init(void)
{
    puts("[BT] bt_ble_module_init\n");
    bt_function_select_init();//把蓝牙发动机、协议栈、回调接口先准备好。
    bredr_handle_register();//注册回调   给经典蓝牙业务注册各种处理函数。
    btstack_init();//启动蓝牙协议栈运行环境，并创建 btstack 任务。让ble_profile_ready = 1 “BLE Profile 已经准备完成”

#if RCSP_MODE
    BT_STATE_INIT();
#endif
}

void bt_connection_enable(void)
{
    if (__this->enable) {
        puts("[BT] bt_connection_enable already enabled\n");
        return;
    }
    puts("[BT] bt_connection_enable\n");
    if (__this->poweroff_timer_id) {
        sys_timeout_del(__this->poweroff_timer_id);
        __this->poweroff_timer_id = 0;
    }
#ifdef CONFIG_LOW_POWER_ENABLE
    low_power_hw_unsleep_lock();
    btctrler_task_init_bredr();
    low_power_hw_unsleep_unlock();
#endif
    __this->enable = 1;
    __this->auto_connection_counter = 0;
    get_remote_device_info_from_vm();
    bt_init_ok_search_index();

#if ((CONFIG_BT_MODE == BT_BQB)||(CONFIG_BT_MODE == BT_PER))
    bt_wait_phone_connect_control(1);
#else
#ifdef CONFIG_DUI_SDK_ENABLE
    bt_wait_connect_and_phone_connect_switch(0);
    /* bt_wait_phone_connect_control(1); */
#else
    bt_wait_phone_connect_control(1);
#endif
#endif
}

static void bt_power_off(void *p)
{
    if (is_1t2_connection() || get_total_connect_dev() > 0) {
        user_send_cmd_prepare(USER_CTRL_PAGE_CANCEL, 0, NULL);
        user_send_cmd_prepare(USER_CTRL_CONNECTION_CANCEL, 0, NULL);
        user_send_cmd_prepare(USER_CTRL_DISCONNECTION_HCI, 0, NULL);
        __this->poweroff_timer_id = sys_timeout_add(NULL, bt_power_off, 100);
        return;
    }
    __this->poweroff_timer_id = 0;
    user_send_cmd_prepare(USER_CTRL_POWER_OFF, 0, NULL);
#ifdef CONFIG_LOW_POWER_ENABLE
    os_time_dly(50);
    low_power_hw_unsleep_lock();
    btctrler_task_close_bredr();
    low_power_hw_unsleep_unlock();
#endif
#if TCFG_BT_SNIFF_ENABLE
    lmp_set_sniff_establish_by_remote(0);
#endif
}

void bt_delete_power_off_timer(void)
{
    if (__this->poweroff_timer_id) {
        sys_timeout_del(__this->poweroff_timer_id);
        __this->poweroff_timer_id = 0;
    }
}

//关闭蓝牙
void bt_connection_disable(void)
{
    if (!__this->enable) {
        return;
    }
    __this->enable = 0;
    if (__this->auto_connection_timer) {
        sys_timer_del(__this->auto_connection_timer);
        __this->auto_connection_timer = 0;
    }
    switch_rf_coexistence_config_table(0);
    bt_wait_phone_connect_control(0);
    user_send_cmd_prepare(USER_CTRL_PAGE_CANCEL, 0, NULL);
    user_send_cmd_prepare(USER_CTRL_CONNECTION_CANCEL, 0, NULL);
    user_send_cmd_prepare(USER_CTRL_DISCONNECTION_HCI, 0, NULL);
    if (!__this->poweroff_timer_id) {
        __this->poweroff_timer_id = sys_timeout_add(NULL, bt_power_off, 500);
    }
    /* user_send_cmd_prepare(USER_CTRL_INQUIRY_CANCEL, 0, NULL); */
}

int bt_music_set_enable(u8 enable)
{
    if (enable) {
        bt_connection_enable();
    } else {
        bt_connection_disable();
    }
    return 0;
}

void bredr_a2dp_open_and_close(void)
{
    if (get_curr_channel_state() & A2DP_CH) {
        puts("start to disconnect a2dp ");
        user_send_cmd_prepare(USER_CTRL_DISCONN_A2DP, 0, NULL);
    } else {
        puts("start to connect a2dp ");
        user_send_cmd_prepare(USER_CTRL_CONN_A2DP, 0, NULL);
    }
}

void bredr_hfp_open_and_close(void)
{
    if (get_curr_channel_state() & HFP_CH) {
        user_send_cmd_prepare(USER_CTRL_HFP_DISCONNECT, 0, NULL);
    } else {
        user_send_cmd_prepare(USER_CTRL_HFP_CMD_BEGIN, 0, NULL);
    }
}

static void bt_close_page_scan(void *p)
{
    bt_wait_phone_connect_control(0);
    __this->auto_stop_page_scan_timer = 0;
}

#if defined CONFIG_WIFI_IDLE_RESUME_BASEBAND_ENABLE
extern void set_bredr_esco_idle_callback(void (*func)(int idle));
extern void wf_set_mac_sys_tx_ctr(int en);
extern void wf_set_mac_sys_rx_ctr(int en);

static void bredr_esco_idle_callback(int idle)
{
    if (idle) {
        wf_set_mac_sys_rx_ctr(1);
        wf_set_mac_sys_tx_ctr(1);
    } else {
        wf_set_mac_sys_tx_ctr(0);
        wf_set_mac_sys_rx_ctr(0);
    }
}
#endif

/*
 * 对应原来的状态处理函数，连接，电话状态等
 */
static int bt_connction_status_event_handler(struct bt_event *bt)
{
    log_info("-+-bt_connction_status_event_handler 0x%x", bt->event);

    switch (bt->event) {
    case BT_STATUS_INIT_OK:
        /*
         * 蓝牙初始化完成
         */
        log_info("===================BT_STATUS_INIT_OK");
#if CONFIG_POWER_ON_ENABLE_BT
        bt_connection_enable();
#else
#if ((CONFIG_BT_MODE == BT_BQB)||(CONFIG_BT_MODE == BT_PER))
        bt_wait_phone_connect_control(1);
#endif
#ifdef CONFIG_LOW_POWER_ENABLE
        btctrler_task_close_bredr();
#endif
#endif
#if BT_NET_CENTRAL_EN && !CONFIG_POWER_ON_ENABLE_BLE
        extern void bt_master_ble_init(void);
        bt_master_ble_init();
#endif
#if TCFG_USER_BLE_ENABLE && CONFIG_POWER_ON_ENABLE_BLE
        if (BT_MODE_IS(BT_BQB)) {
            ble_bqb_test_thread_init();
        } else {
            bt_ble_init();
        }
#endif
#if CONFIG_BT_BREDR_DUT_MODE_ENABLE
        bredr_set_dut_enble(1, 1);
#endif
#if (TCFG_USER_EDR_ENABLE && SPP_TRANS_DATA_EN)
        extern void transport_spp_init(void);
        transport_spp_init();
        bt_wait_phone_connect_control_ext(1, 1);
#endif
#if CONFIG_BLE_MESH_ENABLE
        void bt_ble_mesh_init(void);
        bt_ble_mesh_init();
#ifdef CONFIG_WIFI_ENABLE
        void set_rf_coexistence_mesh_config(u8 enable);
        set_rf_coexistence_mesh_config(2);
#endif
#endif
#if defined CONFIG_WIFI_IDLE_RESUME_BASEBAND_ENABLE
        set_bredr_esco_idle_callback(bredr_esco_idle_callback);
#endif
        break;
    case BT_STATUS_START_CONNECTED:
        log_info(" BT_STATUS_START_CONNECTED");
        break;
    case BT_STATUS_ENCRY_COMPLETE:
        log_info(" BT_STATUS_ENCRY_COMPLETE");
        break;
    case BT_STATUS_SECOND_CONNECTED:
        clear_current_poweron_memory_search_index(0);
    case BT_STATUS_FIRST_CONNECTED:
        log_info("BT_STATUS_CONNECTED");
        sys_auto_sniff_controle(1, NULL);
        sys_power_auto_shutdown_pause();
#if (TCFG_BD_NUM == 2)
        if (get_current_poweron_memory_search_index(NULL) == 0) {
            bt_wait_phone_connect_control(1);
        }
#if TCFG_AUTO_STOP_PAGE_SCAN_TIME
        if (get_total_connect_dev() == 1) {   //当前有一台连接上了
            if (__this->auto_stop_page_scan_timer == 0) {
                __this->auto_stop_page_scan_timer = sys_timeout_add(NULL, bt_close_page_scan, (TCFG_AUTO_STOP_PAGE_SCAN_TIME * 1000));
            }
        } else {
            if (__this->auto_stop_page_scan_timer) {
                sys_timeout_del(__this->auto_stop_page_scan_timer);
                __this->auto_stop_page_scan_timer = 0;
            }
        }
#endif
#endif
        /* user_send_cmd_prepare(USER_CTRL_AVCTP_OPID_SEND_VOL, 0, NULL); */
        if (__this->ai_focus_active) {
            log_info("[AI_FOCUS] skip BT connected prompt");
        } else {
            prompt_player_play("BtSucceed.mp3");
        }
        break;
    case BT_STATUS_FIRST_DISCONNECT:
    case BT_STATUS_SECOND_DISCONNECT:
        log_info("BT_STATUS_DISCONNECT");
        bt_music_ai_resume_cancel();
        bt_music_ai_a2dp_drain_stop(0);
        __this->ai_local_dec_paused = 0;
        if (!__this->ai_focus_active) {
            __this->ai_pause_active = 0;
        }
        __this->ai_resume_pending = 0;
        __this->local_mute = 0;
        /* __this->call_flag = 0; */
        /* __this->media_play_flag = 0; */
        sys_auto_sniff_controle(0, NULL);
#if TCFG_BD_NUM == 2
        if (get_total_connect_dev() == 0)  {
#endif
            sys_power_auto_shutdown_resume();
#ifdef CONFIG_WIFI_ENABLE
            switch_rf_coexistence_config_table(0);
#endif
#if TCFG_BD_NUM == 2
        }
#endif
        if (__this->ai_focus_active) {
            __this->ai_pause_active = 1;
            log_info("[AI_FOCUS] skip BT disconnect prompt");
        } else {
            prompt_player_play("BtDisc.mp3");
        }
        break;
    //phone status deal
    case BT_STATUS_PHONE_INCOME:
        log_info("BT_STATUS_PHONE_INCOME");
        //此处要关掉混响
        esco_dump_packet = ESCO_DUMP_PACKET_CALL;

        u8 tmp_bd_addr[6];
        memcpy(tmp_bd_addr, bt->args, 6);
        /*
         *(1)1t2有一台通话的时候，另一台如果来电不要提示
         *(2)1t2两台同时来电，先来的提示，后来的不播
         */
        if ((check_esco_state_via_addr(tmp_bd_addr) != BD_ESCO_BUSY_OTHER) && (__this->phone_ring_flag == 0)) {
#if BT_INBAND_RINGTONE
            extern u8 get_device_inband_ringtone_flag(void);
            __this->inband_ringtone = get_device_inband_ringtone_flag();
#else
            __this->inband_ringtone = 0;
            lmp_private_esco_suspend_resume(3);
#endif
            __this->phone_ring_flag = 1;
            __this->phone_income_flag = 1;
            phone_ring_play_start();
            user_send_cmd_prepare(USER_CTRL_HFP_CALL_CURRENT, 0, NULL); //发命令获取电话号码
        } else {
            log_info("SCO busy now:%d,%d", check_esco_state_via_addr(tmp_bd_addr), __this->phone_ring_flag);
        }
        break;
    case BT_STATUS_PHONE_OUT:
        log_info("BT_STATUS_PHONE_OUT");
        lmp_private_esco_suspend_resume(4);
        esco_dump_packet = ESCO_DUMP_PACKET_CALL;
        __this->phone_income_flag = 0;
        user_send_cmd_prepare(USER_CTRL_HFP_CALL_CURRENT, 0, NULL); //发命令获取电话号码
        break;
    case BT_STATUS_PHONE_ACTIVE:
        log_info("BT_STATUS_PHONE_ACTIVE");
        if (__this->phone_call_dec_begin) {
            log_info("call_active,dump_packet clear");
            esco_dump_packet = ESCO_DUMP_PACKET_DEFAULT;
        }
        if (__this->phone_ring_flag) {
            __this->phone_ring_flag = 0;
            if (__this->phone_timer_id) {
                sys_timeout_del(__this->phone_timer_id);
                __this->phone_timer_id = 0;
            }
        }
        lmp_private_esco_suspend_resume(4);
        __this->phone_income_flag = 0;
        __this->phone_num_flag = 0;
        __this->phone_con_sync_num_ring = 0;
        __this->phone_con_sync_ring = 0;
        log_info("phone_active:%d", __this->call_volume);
        break;
    case BT_STATUS_PHONE_HANGUP:
        esco_dump_packet = ESCO_DUMP_PACKET_CALL;
        log_info("phone_hangup");
        if (__this->phone_ring_flag) {
            __this->phone_ring_flag = 0;
            if (__this->phone_timer_id) {
                sys_timeout_del(__this->phone_timer_id);
                __this->phone_timer_id = 0;
            }
        }
        lmp_private_esco_suspend_resume(4);
        __this->phone_num_flag = 0;
        __this->phone_con_sync_num_ring = 0;
        __this->phone_con_sync_ring = 0;
        break;
    case BT_STATUS_PHONE_NUMBER:
        log_info("BT_STATUS_PHONE_NUMBER");
        u8 *phone_number = (u8 *)bt->value;
        if (__this->phone_num_flag == 1) {
            break;
        }
        __this->income_phone_len = 0;
        memset(__this->income_phone_num, '\0', sizeof(__this->income_phone_num));
        for (int i = 0; i < strlen((const char *)phone_number); i++) {
            if (phone_number[i] >= '0' && phone_number[i] <= '9') {
                //过滤，只有数字才能报号
                __this->income_phone_num[__this->income_phone_len++] = phone_number[i];
                if (__this->income_phone_len >= sizeof(__this->income_phone_num)) {
                    break;    /*buffer 空间不够，后面不要了*/
                }
            }
        }
        if (__this->income_phone_len > 0) {
            __this->phone_num_flag = 1;
        } else {
            log_error("PHONE_NUMBER len err");
        }
        break;
    case BT_STATUS_INBAND_RINGTONE:
        log_info("BT_STATUS_INBAND_RINGTONE");
#if BT_INBAND_RINGTONE
        __this->inband_ringtone = bt->value;
#else
        __this->inband_ringtone = 0;
#endif
        break;
    case BT_STATUS_BEGIN_AUTO_CON:
        log_info("BT_STATUS_BEGIN_AUTO_CON");
        break;
    case BT_STATUS_A2DP_MEDIA_START:
        log_info(" BT_STATUS_A2DP_MEDIA_START");
        __this->call_flag = 0;
        __this->mute = __this->local_mute ? 1 : 0;
        if (!__this->dec_server) {
            __this->dec_server = earphone_a2dp_audio_codec_open(bt->value, __this->media_volume);//A2DP_CODEC_SBC);
            if (__this->dec_server) {
                __this->media_play_flag = 1;
            }
        }
        bt_music_player_time_timer_deal(1);
        if (__this->ai_focus_active) {
            bt_music_local_mute_set(1);
        } else if (__this->ai_resume_pending) {
            bt_music_ai_resume_cancel();
            __this->ai_resume_pending = 0;
            bt_music_local_mute_set(0);
            log_info("[AI_FOCUS] A2DP resumed");
        }
        break;
    case BT_STATUS_A2DP_MEDIA_STOP:
        log_info(" BT_STATUS_A2DP_MEDIA_STOP");
        if (__this->ai_focus_active) {
            __this->ai_pause_active = 1;
            __this->ai_resume_pending = 0;
            __this->ai_local_dec_paused = 0;
            bt_music_ai_resume_cancel();
            bt_music_ai_a2dp_drain_stop(0);
        }
        if (__this->a2dp_drop_frame_timer) {
            sys_timeout_del(__this->a2dp_drop_frame_timer);
            __this->a2dp_drop_frame_timer = 0;
        }
        __this->ai_a2dp_drain_active = 0;
        bt_music_player_time_timer_deal(0);
        if (__this->dec_server) {
            __this->dec_server = NULL;
            earphone_a2dp_audio_codec_close();
        }
        __this->media_play_flag = 0;
#if (TCFG_BD_NUM == 2)
        extern void free_a2dp_using_decoder_conn(void);
        free_a2dp_using_decoder_conn();
#endif
        break;
    case BT_STATUS_SCO_STATUS_CHANGE:
        log_info(" BT_STATUS_SCO_STATUS_CHANGE len:%d ,type:%d", (bt->value >> 16), (bt->value & 0x0000ffff));
        if (bt->value != 0xff) {
#ifdef CONFIG_WIFI_ENABLE
            wl_set_beaconlosttime(0);
#endif
            if (!__this->dec_server) {
                __this->dec_server = phone_call_begin(&bt->value, __this->call_volume);
            }
            __this->call_flag = 1;
            __this->phone_call_dec_begin = 1;
            if (get_call_status() == BT_CALL_ACTIVE) {
                log_info("dec_begin,dump_packet clear");
                esco_dump_packet = ESCO_DUMP_PACKET_DEFAULT;
            }
        } else {
#ifdef CONFIG_WIFI_ENABLE
            wl_set_beaconlosttime(-1);
#endif
            __this->phone_call_dec_begin = 0;
            esco_dump_packet = ESCO_DUMP_PACKET_CALL;
            if (__this->dec_server) {
                phone_call_end();
                __this->dec_server = NULL;
            }
            __this->call_flag = 0;
        }
        break;
    case BT_STATUS_CALL_VOL_CHANGE:
        log_info(" BT_STATUS_CALL_VOL_CHANGE %d", bt->value);
        u8 volume = 100 * bt->value / 15;
        u8 call_status = get_call_status();
        __this->call_volume = volume;
        if ((call_status == BT_CALL_ACTIVE) || (call_status == BT_CALL_OUTGOING) || __this->siri_stu) {
            struct bt_event evt = {0};
            evt.event = BT_MUSIC_DEC_EVENT_VOL_SET;
            evt.value = volume;
            bt_audio_volume_set(volume);
            bt_event_notify(BT_EVENT_FROM_USER, &evt);
        } else if (call_status != BT_CALL_HANGUP) {
            /*只保存，不设置到dac*/
            __this->call_volume = volume;
        }
        break;
    case BT_STATUS_SNIFF_STATE_UPDATE:
        log_info(" BT_STATUS_SNIFF_STATE_UPDATE %d", bt->value);    //0退出SNIFF
        if (bt->value == 0) {
            sys_auto_sniff_controle(1, bt->args);
        } else {
            sys_auto_sniff_controle(0, bt->args);
        }
        break;
    case BT_STATUS_LAST_CALL_TYPE_CHANGE:
        log_info("BT_STATUS_LAST_CALL_TYPE_CHANGE:%d", bt->value);
        __this->last_call_type = bt->value;
        break;
    case BT_STATUS_CONN_HFP_CH:
        if ((!is_1t2_connection()) && (get_current_poweron_memory_search_index(NULL))) { //回连下一个device
            if (get_esco_coder_busy_flag()) {
                clear_current_poweron_memory_search_index(0);
            } else {
                user_send_cmd_prepare(USER_CTRL_START_CONNECTION, 0, NULL);
            }
        }
        break;
    case BT_STATUS_PHONE_MANUFACTURER:
        log_info("BT_STATUS_PHONE_MANUFACTURER:%d", bt->value);
        extern const u8 hid_conn_depend_on_dev_company;
        if (hid_conn_depend_on_dev_company) {
            if (bt->value) {
                //user_send_cmd_prepare(USER_CTRL_HID_CONN, 0, NULL);
            } else {
                user_send_cmd_prepare(USER_CTRL_HID_DISCONNECT, 0, NULL);
            }
        }
        sys_timeout_add(NULL, sync_call_volume_timer, 500);
        break;
    case BT_STATUS_VOICE_RECOGNITION:
        log_info(" BT_STATUS_VOICE_RECOGNITION:%d", bt->value);
        esco_dump_packet = ESCO_DUMP_PACKET_DEFAULT;
        /* put_buf(bt, sizeof(struct bt_event)); */
        __this->siri_stu = bt->value;
        break;
    case BT_STATUS_AVRCP_INCOME_OPID:
#define AVC_VOLUME_UP			0x41
#define AVC_VOLUME_DOWN			0x42
        log_info("BT_STATUS_AVRCP_INCOME_OPID:%d", bt->value);
        if (bt->value == AVC_VOLUME_UP) {

        }
        if (bt->value == AVC_VOLUME_DOWN) {

        }
        break;
    case BT_STATUS_RECONN_OR_CONN:
        log_info(" BT_STATUS_RECONN_OR_CONN");
#if USER_SUPPORT_PROFILE_PAN
        user_pan_send_cmd(NULL, 2, 0, NULL);
#endif
        break;
    default:
        log_info(" BT STATUS DEFAULT");
        break;
    }

    return 0;
}

static void bt_send_pair(u8 en)
{
    user_send_cmd_prepare(USER_CTRL_PAIR, 1, &en);
}

static u8 bt_hci_event_filter(struct bt_event *bt)
{
    if (bt->event == HCI_EVENT_VENDOR_REMOTE_TEST) {
        if (0 == bt->value) {
            set_remote_test_flag(0);
            /* log_debug("clear_test_box_flag"); */
            return 0;
        } else {
#if TCFG_USER_BLE_ENABLE && TRANS_DATA_EN
            //1:edr con;2:ble con;
            if (1 == bt->value) {
                extern void bt_ble_adv_enable(u8 enable);
                bt_ble_adv_enable(0);
            }
#endif
        }
    }

    if ((bt->event != HCI_EVENT_CONNECTION_COMPLETE) ||
        ((bt->event == HCI_EVENT_CONNECTION_COMPLETE) && (bt->value != ERROR_CODE_SUCCESS))) {
#if TCFG_TEST_BOX_ENABLE
        if (chargestore_get_testbox_status()) {
            if (get_remote_test_flag()) {
                chargestore_clear_connect_status();
            }
            //return 0;
        }
#endif
        if (get_remote_test_flag() \
            && !(HCI_EVENT_DISCONNECTION_COMPLETE == bt->event) \
            && !(HCI_EVENT_VENDOR_REMOTE_TEST == bt->event)) {
            log_info("cpu reset");
            /* cpu_reset(); */
        }
    }

    return 1;
}

static int bt_hci_event_handler(struct bt_event *bt)
{
    //对应原来的蓝牙连接上断开处理函数  ,bt->value=reason
    log_info("+-+bt_hci_event_handler reason 0x%x", bt->event);

#ifdef CONFIG_WIFIBOX_ENABLE
    if (bt->event == HCI_EVENT_VENDOR_REMOTE_TEST) {
        int wifibox_bt_connect_post(void);
        wifibox_bt_connect_post();
    }
#endif

    if (bt_hci_event_filter(bt) == 0) {
        return 0;
    }

    switch (bt->event) {
    case HCI_EVENT_INQUIRY_COMPLETE:
        log_info(" HCI_EVENT_INQUIRY_COMPLETE");
        break;
    case HCI_EVENT_IO_CAPABILITY_REQUEST:
        log_info(" HCI_EVENT_IO_CAPABILITY_REQUEST");
        break;
    case HCI_EVENT_USER_CONFIRMATION_REQUEST:
        log_info(" HCI_EVENT_USER_CONFIRMATION_REQUEST");
        ///<可通过按键来确认是否配对 1：配对   0：取消
        bt_send_pair(1);
        break;
    case HCI_EVENT_USER_PASSKEY_REQUEST:
        log_info(" HCI_EVENT_USER_PASSKEY_REQUEST");
        ///<可以开始输入6位passkey
        break;
    case HCI_EVENT_USER_PRESSKEY_NOTIFICATION:
        log_info(" HCI_EVENT_USER_PRESSKEY_NOTIFICATION %x", bt->value);
        ///<可用于显示输入passkey位置 value 0:start  1:enrer  2:earse   3:clear  4:complete
        break;
    case HCI_EVENT_PIN_CODE_REQUEST :
        log_info("HCI_EVENT_PIN_CODE_REQUEST");
        bt_send_pair(1);
        break;
    case HCI_EVENT_VENDOR_NO_RECONN_ADDR :
        log_info("HCI_EVENT_VENDOR_NO_RECONN_ADDR");
    case HCI_EVENT_DISCONNECTION_COMPLETE :
        log_info("HCI_EVENT_DISCONNECTION_COMPLETE");
#if (TCFG_AUTO_STOP_PAGE_SCAN_TIME && TCFG_BD_NUM == 2)
        if (get_total_connect_dev() == 1) {   //当前有一台连接上了
            if (__this->auto_stop_page_scan_timer == 0) {
                __this->auto_stop_page_scan_timer = sys_timeout_add(NULL, bt_close_page_scan, (TCFG_AUTO_STOP_PAGE_SCAN_TIME * 1000));
            }
        } else {
            if (__this->auto_stop_page_scan_timer) {
                sys_timeout_del(__this->auto_stop_page_scan_timer);
                __this->auto_stop_page_scan_timer = 0;
            }
        }
#endif
#if (TCFG_BD_NUM == 2)
        if ((bt->value == ERROR_CODE_CONNECTION_REJECTED_DUE_TO_UNACCEPTABLE_BD_ADDR) ||
            (bt->value == ERROR_CODE_CONNECTION_ACCEPT_TIMEOUT_EXCEEDED)) {
            /*
             *连接接受超时
             *如果支持1t2，可以选择继续回连下一台，除非已经回连完毕
             */
            if (get_current_poweron_memory_search_index(NULL)) {
                user_send_cmd_prepare(USER_CTRL_START_CONNECTION, 0, NULL);
                break;
            }
        }
#endif
#ifndef CONFIG_DUI_SDK_ENABLE
        bt_wait_phone_connect_control(1);
#else
        user_send_cmd_prepare(USER_CTRL_WRITE_CONN_ENABLE, 0, NULL);
#endif
        break;
    case BTSTACK_EVENT_HCI_CONNECTIONS_DELETE:
    case HCI_EVENT_CONNECTION_COMPLETE:
        log_info("HCI_EVENT_CONNECTION_COMPLETE : 0x%x", bt->value);
        switch (bt->value) {
        case ERROR_CODE_SUCCESS :
            log_info("ERROR_CODE_SUCCESS");
            if (__this->auto_connection_timer) {
                sys_timeout_del(__this->auto_connection_timer);
                __this->auto_connection_timer = 0;
            }
            __this->auto_connection_counter = 0;
            bt_wait_phone_connect_control(0);
            user_send_cmd_prepare(USER_CTRL_ALL_SNIFF_EXIT, 0, NULL);
            break;

        case ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION   :
#ifdef CONFIG_WIFIBOX_ENABLE
            if (get_wbcp_connect_status()) {
                break;
            }
#endif
        case ERROR_CODE_PIN_OR_KEY_MISSING:
            log_info(" ERROR_CODE_PIN_OR_KEY_MISSING");
        case ERROR_CODE_SYNCHRONOUS_CONNECTION_LIMIT_TO_A_DEVICE_EXCEEDED :
        case ERROR_CODE_CONNECTION_REJECTED_DUE_TO_LIMITED_RESOURCES:
        case ERROR_CODE_CONNECTION_REJECTED_DUE_TO_UNACCEPTABLE_BD_ADDR:
        case ERROR_CODE_CONNECTION_ACCEPT_TIMEOUT_EXCEEDED  :
        case ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST :
        case ERROR_CODE_AUTHENTICATION_FAILURE :
        case CUSTOM_BB_AUTO_CANCEL_PAGE:
#if (TCFG_AUTO_STOP_PAGE_SCAN_TIME && TCFG_BD_NUM == 2)
            if (get_total_connect_dev() == 1) {   //当前有一台连接上了
                if (__this->auto_stop_page_scan_timer == 0) {
                    __this->auto_stop_page_scan_timer = sys_timeout_add(NULL, bt_close_page_scan, (TCFG_AUTO_STOP_PAGE_SCAN_TIME * 1000));
                }
            } else {
                if (__this->auto_stop_page_scan_timer) {
                    sys_timeout_del(__this->auto_stop_page_scan_timer);
                    __this->auto_stop_page_scan_timer = 0;
                }
            }
#endif
#if (TCFG_BD_NUM == 2)
            if ((bt->value == ERROR_CODE_CONNECTION_REJECTED_DUE_TO_UNACCEPTABLE_BD_ADDR) ||
                (bt->value == ERROR_CODE_CONNECTION_ACCEPT_TIMEOUT_EXCEEDED)) {
                /*
                 *连接接受超时
                 *如果支持1t2，可以选择继续回连下一台，除非已经回连完毕
                 */
                if (get_current_poweron_memory_search_index(NULL)) {
                    user_send_cmd_prepare(USER_CTRL_START_CONNECTION, 0, NULL);
                    break;
                }
            }
#endif
            bt_wait_phone_connect_control(1);
            break;
        case ERROR_CODE_PAGE_TIMEOUT:
            log_info(" ERROR_CODE_PAGE_TIMEOUT");
            if (__this->auto_connection_timer) {
                sys_timer_del(__this->auto_connection_timer);
                __this->auto_connection_timer = 0;
            }
#if (TCFG_BD_NUM == 2)
            if (get_current_poweron_memory_search_index(NULL)) {
                user_send_cmd_prepare(USER_CTRL_START_CONNECTION, 0, NULL);
                break;
            }
#endif
            bt_wait_phone_connect_control(1);
            break;
        case ERROR_CODE_CONNECTION_TIMEOUT:
            log_info(" ERROR_CODE_CONNECTION_TIMEOUT");
#ifdef CONFIG_WIFIBOX_ENABLE
            if (get_wbcp_connect_status()) {
                break;
            }
#endif
            if (!get_remote_test_flag() && !get_esco_busy_flag()) {
                __this->auto_connection_counter = (TIMEOUT_CONN_TIME * 1000);
                memcpy(__this->auto_connection_addr, bt->args, 6);
                if (__this->auto_connection_timer) {
                    sys_timer_del(__this->auto_connection_timer);
                    __this->auto_connection_timer = 0;
                }
#if ((CONFIG_BT_MODE == BT_BQB)||(CONFIG_BT_MODE == BT_PER))
                bt_wait_phone_connect_control(1);
#else
                user_send_cmd_prepare(USER_CTRL_PAGE_CANCEL, 0, NULL);
                bt_wait_connect_and_phone_connect_switch(0);
#endif
                //user_send_cmd_prepare(USER_CTRL_START_CONNEC_VIA_ADDR, 6, bt->args);
            } else {
                bt_wait_phone_connect_control(1);
            }
            break;
        case ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS  :
            log_info("ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS");
            if (!get_remote_test_flag() && !get_esco_busy_flag()) {
                __this->auto_connection_counter = (8 * 1000);
                memcpy(__this->auto_connection_addr, bt->args, 6);
                if (__this->auto_connection_timer) {
                    sys_timer_del(__this->auto_connection_timer);
                    __this->auto_connection_timer = 0;
                }
                bt_wait_connect_and_phone_connect_switch(0);
            } else {
                bt_wait_phone_connect_control(1);
            }
            break;
        default:
            break;
        }

        break;
    default:
        break;
    }

    return 0;
}

#if (TCFG_USER_EDR_ENABLE && SPP_TRANS_DATA_EN)
void bt_wait_phone_connect_control_ext(u8 inquiry_en, u8 page_scan_en)
{
    if (inquiry_en) {
        user_send_cmd_prepare(USER_CTRL_WRITE_SCAN_ENABLE, 0, NULL);
    } else {
        user_send_cmd_prepare(USER_CTRL_WRITE_SCAN_DISABLE, 0, NULL);
    }

    if (page_scan_en) {
        user_send_cmd_prepare(USER_CTRL_WRITE_CONN_ENABLE, 0, NULL);
    } else {
        user_send_cmd_prepare(USER_CTRL_WRITE_CONN_DISABLE, 0, NULL);
    }
}

static int bt_hci_spp_event_handler(struct bt_event *bt)
{
    //对应原来的蓝牙连接上断开处理函数  ,bt->value=reason
    log_info("bt_hci_event_handler reason %x %x", bt->event, bt->value);

    switch (bt->event) {
    case HCI_EVENT_INQUIRY_COMPLETE:
        log_info(" HCI_EVENT_INQUIRY_COMPLETE");
        /* bt_hci_event_inquiry(bt); */
        break;
    case HCI_EVENT_USER_CONFIRMATION_REQUEST:
        log_info(" HCI_EVENT_USER_CONFIRMATION_REQUEST");
        ///<可通过按键来确认是否配对 1：配对   0：取消
        bt_send_pair(1);
        break;
    case HCI_EVENT_USER_PASSKEY_REQUEST:
        log_info(" HCI_EVENT_USER_PASSKEY_REQUEST");
        ///<可以开始输入6位passkey
        break;
    case HCI_EVENT_USER_PRESSKEY_NOTIFICATION:
        log_info(" HCI_EVENT_USER_PRESSKEY_NOTIFICATION %x", bt->value);
        ///<可用于显示输入passkey位置 value 0:start  1:enrer  2:earse   3:clear  4:complete
        break;
    case HCI_EVENT_PIN_CODE_REQUEST :
        log_info("HCI_EVENT_PIN_CODE_REQUEST");
        bt_send_pair(1);
        break;
    case HCI_EVENT_VENDOR_NO_RECONN_ADDR :
        log_info("HCI_EVENT_VENDOR_NO_RECONN_ADDR");
        bt_wait_phone_connect_control_ext(1, 1);
        break;
    case HCI_EVENT_DISCONNECTION_COMPLETE :
        log_info("HCI_EVENT_DISCONNECTION_COMPLETE");
        bt_wait_phone_connect_control_ext(1, 1);
        break;
    case BTSTACK_EVENT_HCI_CONNECTIONS_DELETE:
    case HCI_EVENT_CONNECTION_COMPLETE:
        log_info(" HCI_EVENT_CONNECTION_COMPLETE");
        switch (bt->value) {
        case ERROR_CODE_SUCCESS :
            log_info("ERROR_CODE_SUCCESS");
            bt_wait_phone_connect_control_ext(0, 0);
            break;
        case ERROR_CODE_PIN_OR_KEY_MISSING:
            log_info(" ERROR_CODE_PIN_OR_KEY_MISSING");
        case ERROR_CODE_SYNCHRONOUS_CONNECTION_LIMIT_TO_A_DEVICE_EXCEEDED :
        case ERROR_CODE_CONNECTION_REJECTED_DUE_TO_LIMITED_RESOURCES:
        case ERROR_CODE_CONNECTION_REJECTED_DUE_TO_UNACCEPTABLE_BD_ADDR:
        case ERROR_CODE_CONNECTION_ACCEPT_TIMEOUT_EXCEEDED  :
        case ERROR_CODE_REMOTE_USER_TERMINATED_CONNECTION   :
        case ERROR_CODE_CONNECTION_TERMINATED_BY_LOCAL_HOST :
        case ERROR_CODE_AUTHENTICATION_FAILURE :
        case CUSTOM_BB_AUTO_CANCEL_PAGE:
            bt_wait_phone_connect_control_ext(1, 1);
            break;
        case ERROR_CODE_PAGE_TIMEOUT:
            log_info(" ERROR_CODE_PAGE_TIMEOUT");
            bt_wait_phone_connect_control_ext(1, 1);
            break;
        case ERROR_CODE_CONNECTION_TIMEOUT:
            log_info(" ERROR_CODE_CONNECTION_TIMEOUT");
            bt_wait_phone_connect_control_ext(1, 1);
            break;
        case ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS  :
            log_info("ERROR_CODE_ACL_CONNECTION_ALREADY_EXISTS");
            bt_wait_phone_connect_control_ext(1, 1);
            break;
        default:
            break;
        }
        break;
    default:
        break;

    }

    return 0;
}
#endif

static int bt_music_decode_event_handler(struct bt_event *bt)
{
    switch (bt->event) {
    case BT_MUSIC_DEC_EVENT_VOL_SET:
        if (__this->dec_server) {
            union audio_req req = {0};
            req.dec.cmd     = AUDIO_DEC_SET_VOLUME;
            req.dec.volume  = bt->value;
            server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
        }
        break;
    case BT_MUSIC_DEC_EVENT_MUTE_SET:
        if (__this->dec_server) {
            if (__this->local_mute) {
                break;
            }
            puts("bt set no mute");
            __this->mute = 0;
            union audio_req req = {0};
            req.dec.cmd = AUDIO_DEC_DIGITAL_MUTE_SET;
            req.dec.attr = 0;
            return server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
        }
        break;
    case BT_MUSIC_DEC_EVENT_LOCAL_VOL_SET:
        if (__this->dec_server) {
            union audio_req req = {0};
            req.dec.cmd     = AUDIO_DEC_SET_VOLUME;
            req.dec.volume  = bt->value;
            return server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
        }
        break;
    case BT_MUSIC_DEC_EVENT_LOCAL_MUTE_SET:
        if (__this->dec_server) {
            union audio_req req = {0};
            __this->local_mute = bt->value ? 1 : 0;
            __this->mute = bt->value ? 1 : 0;
            req.dec.cmd = AUDIO_DEC_DIGITAL_MUTE_SET;
            req.dec.attr = bt->value ? AUDIO_ATTR_DEC_MUTE_EN : 0;
            return server_request(__this->dec_server, AUDIO_REQ_DEC, &req);
        }
        break;
    default:
        break;
    }

    return 0;
}

int bt_event_handler(struct sys_event *event)
{
    if (event->from == BT_EVENT_FROM_CON) {
        return bt_connction_status_event_handler((struct bt_event *)event->payload);
    } else if (event->from == BT_EVENT_FROM_HCI) {
#if (TCFG_USER_EDR_ENABLE && SPP_TRANS_DATA_EN)
        /* return bt_hci_spp_event_handler((struct bt_event *)event->payload); */
#endif
        return bt_hci_event_handler((struct bt_event *)event->payload);
    } else if (event->from == BT_EVENT_FROM_USER) {
        return bt_music_decode_event_handler((struct bt_event *)event->payload);
    }
    return false;
}

#endif
