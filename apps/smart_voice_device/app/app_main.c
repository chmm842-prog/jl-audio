#include "system/includes.h"
#include "app_config.h"
#include "os/os_api.h"
#include "event/bt_event.h"
#include "event/device_event.h"
#include "event/net_event.h"
#include "wifi/wifi_connect.h"
#include "net/config_network.h"
#include "voice_session.h"
#include "ph4_ph6_led_test.h"
#if TCFG_USER_BLE_ENABLE && BT_NET_CFG_EN
extern void ble_cfg_net_result_notify(int event);
#endif

#ifdef CONFIG_ASR_ALGORITHM
extern int aisp_open(u16 sample_rate);
#endif

/* SDK interrupt routing table. */
const struct irq_info irq_info_table[] = {
#ifdef CONFIG_IPMASK_ENABLE
    { IRQ_SOFT5_IDX, 6, 0 },
    { IRQ_SOFT4_IDX, 6, 1 },
#endif
#if CPU_CORE_NUM == 1
    { IRQ_SOFT5_IDX, 7, 0 },
    { IRQ_SOFT4_IDX, 7, 1 },
    { -2, -2, -2 },
#endif
    { -1, -1, -1 },
};

/* Static stacks used by SDK-owned tasks. */
#define SYS_TIMER_STK_SIZE 512
#define SYS_TIMER_Q_SIZE 128
static u8 sys_timer_tcb_stk_q[sizeof(StaticTask_t) +
                               SYS_TIMER_STK_SIZE * 4 +
                               sizeof(struct task_queue) +
                               SYS_TIMER_Q_SIZE] ALIGNE(4);

#define SYSTIMER_STK_SIZE 256
static u8 systimer_tcb_stk_q[sizeof(StaticTask_t) +
                              SYSTIMER_STK_SIZE * 4] ALIGNE(4);

#define SYS_EVENT_STK_SIZE 512
static u8 sys_event_tcb_stk_q[sizeof(StaticTask_t) +
                               SYS_EVENT_STK_SIZE * 4] ALIGNE(4);

#define APP_CORE_STK_SIZE 2048
#define APP_CORE_Q_SIZE 1024
static u8 app_core_tcb_stk_q[sizeof(StaticTask_t) +
                              APP_CORE_STK_SIZE * 4 +
                              sizeof(struct task_queue) +
                              APP_CORE_Q_SIZE] ALIGNE(4);

/* Static stacks used by Wi-Fi worker threads. */
#define WIFI_TASKLET_STK_SIZE 1400
static u8 wifi_tasklet_tcb_stk_q[sizeof(struct thread_parm) +
                                  WIFI_TASKLET_STK_SIZE * 4] ALIGNE(4);

#define WIFI_CMDQ_STK_SIZE 300
static u8 wifi_cmdq_tcb_stk_q[sizeof(struct thread_parm) +
                               WIFI_CMDQ_STK_SIZE * 4] ALIGNE(4);

#define WIFI_MLME_STK_SIZE 700
static u8 wifi_mlme_tcb_stk_q[sizeof(struct thread_parm) +
                               WIFI_MLME_STK_SIZE * 4] ALIGNE(4);

#define WIFI_RX_STK_SIZE 256
static u8 wifi_rx_tcb_stk_q[sizeof(struct thread_parm) +
                             WIFI_RX_STK_SIZE * 4] ALIGNE(4);

/* Runtime tasks for radar, voice, Wi-Fi and Bluetooth product paths. */
const struct task_info task_info_table[] = {
    {"thread_fork_kill", 25, 256, 0},
    {"app_core", 15, APP_CORE_STK_SIZE, APP_CORE_Q_SIZE, app_core_tcb_stk_q},
    {"sys_event", 29, SYS_EVENT_STK_SIZE, 0, sys_event_tcb_stk_q},
    {"systimer", 14, SYSTIMER_STK_SIZE, 0, systimer_tcb_stk_q},
    {"sys_timer", 9, SYS_TIMER_STK_SIZE, SYS_TIMER_Q_SIZE, sys_timer_tcb_stk_q},
    {"audio_server", 16, 512, 64},
    {"audio_mix", 28, 512, 0},
    {"audio_encoder", 12, 384, 64},
    {"speex_encoder", 13, 512, 0},
    {"mp3_encoder", 13, 768, 0},
    {"opus_encoder", 13, 1536, 0},
    {"vir_dev_task", 14, 256, 0},
    {"amr_encoder", 13, 1024, 0},
    {"cvsd_encoder", 13, 512, 0},
    {"vad_encoder", 14, 768, 0},
    {"aec_encoder", 13, 1024, 0},
    {"dns_encoder", 13, 512, 0},
    {"msbc_encoder", 13, 256, 0},
    {"sbc_encoder", 13, 512, 0},
    {"adpcm_encoder", 13, 512, 0},
    {"echo_deal", 11, 1024, 32},
#if RCSP_MODE
    {"rcsp", 4, 768, 128},
    {"dev_mg", 3, 512, 512},
#endif
#ifdef CONFIG_WIFI_ENABLE
    {"tcpip_thread", 16, 800, 0},
    {"tasklet", 10, WIFI_TASKLET_STK_SIZE, 0, wifi_tasklet_tcb_stk_q},
    {"RtmpMlmeTask", 17, WIFI_MLME_STK_SIZE, 0, wifi_mlme_tcb_stk_q},
    {"RtmpCmdQTask", 17, WIFI_CMDQ_STK_SIZE, 0, wifi_cmdq_tcb_stk_q},
    {"wl_rx_irq_thread", 7, WIFI_RX_STK_SIZE, 0, wifi_rx_tcb_stk_q},
#endif
#ifdef CONFIG_BT_ENABLE
#if CPU_CORE_NUM > 1
    {"#C0btencry", 14, 512, 128},
    {"#C0btctrler", 19, 512, 384},
    {"#C0btstack", 18, 1024, 384},
#else
    {"btencry", 14, 512, 128},
    {"btctrler", 19, 512, 384},
    {"btstack", 18, 768, 384},
#endif
#endif
    {0, 0},
};

static void app_default_net_event_handler(struct net_event *net)
{
    if (!net || ASCII_StrCmp(net->arg, "net", 4)) {
        return;
    }

    switch (net->event) {
    case NET_CONNECT_TIMEOUT_NOT_FOUND_SSID:
    case NET_CONNECT_ASSOCIAT_FAIL:
#if TCFG_USER_BLE_ENABLE && BT_NET_CFG_EN
        ble_cfg_net_result_notify(net->event);
#endif
        break;
    case NET_EVENT_SMP_CFG_FINISH:
        if (is_in_config_network_state()) {
            config_network_stop();
        }
        config_network_connect();
        break;
    case NET_EVENT_CONNECTED:
#if TCFG_USER_BLE_ENABLE && BT_NET_CFG_EN
        ble_cfg_net_result_notify(net->event);
#endif
        break;
    case NET_SMP_CFG_COMPLETED:
#ifdef CONFIG_AIRKISS_NET_CFG
        wifi_smp_set_ssid_pwd();
#endif
        break;
    case NET_EVENT_DISCONNECTED_AND_REQ_CONNECT:
        wifi_return_sta_mode();
        break;
    default:
        break;
    }
}

void app_default_event_handler(struct sys_event *event)
{
    if (!event) {
        return;
    }

    if (event->type == SYS_NET_EVENT) {
        app_default_net_event_handler((struct net_event *)event->payload);
        return;
    }

#if RCSP_MODE
    if (event->type == SYS_BT_EVENT &&
        event->from == BT_EVENT_FROM_BLE_RCSP_UPDATE) {
        struct bt_event *bt = (struct bt_event *)event->payload;
        JL_rcsp_update_msg_deal(NULL, bt->event, bt->args);
    }
#endif
}

void app_main(void)
{
    ph4_ph6_led_test_init();
    struct intent it;//告诉框架：我要启动哪个 app 启动后第一件事做什么

    puts("------------- Smart Voice Device -------------\n");

    voice_session_init();  //初始化语音会话模块，：只装好"按键监视器"，录音系统还没启动！
    voice_session_dump_status();   //把语音模块状态打印出来

#ifdef CONFIG_ASR_ALGORITHM
    {
        int err = aisp_open(16000);    //打开语音识别引擎
        printf("[ASR] wakeup open %s, err=%d\n", err ? "fail" : "ok", err);
    }
#endif

    init_intent(&it);
    it.name = "product_app";
    it.action = 0;
    start_app(&it);
}
