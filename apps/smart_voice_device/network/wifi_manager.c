#include "init.h"
#include "wifi/wifi_connect.h"
#include "lwip/sockets.h"
#include "lwip/netdb.h"
#include "lwip/dns.h"
#include "lwip/ip.h"
#include "os/os_api.h"
#include "lwip.h"
#include "server/server_core.h"
#include "system/timer.h"
#include "asm/debug.h"
#include "app_config.h"
#include "json_c/json_tokener.h"
#include "server/net_server.h"
#include "streaming_media_server/fenice_config.h"
#include "event/net_event.h"
#include "syscfg/syscfg_id.h"
#include "sock_api/sock_api.h"
#include "asm/rf_coexistence_config.h"
#include "asm/crc16.h"
#include "websocket_client.h"
#include "bt_manager.h"
#include "wifi_manager.h"
#include "wifi_credentials.h"

#ifdef CONFIG_NET_ENABLE

#ifdef CONFIG_ASSIGN_MACADDR_ENABLE
#include "net/assign_macaddr.h"
#include "net/config_network.h"
#endif
#ifdef CONFIG_WIFIBOX_ENABLE
#include "client.h"
#endif

#define CONNECT_TIMEOUT_SEC 60
#define WIFI_BOOT_SAVED_RETRY_MAX 3
#define WIFI_BOOT_SAVED_RETRY_MS  1200
enum {
    RF_TEST_CLOSE = 0,
    WIFI_MP_TEST_MODE,
    WIFI_STA_TEST_MODE,
    WIFI_AP_TEST_MODE,
    BT_DUT_TEST_MODE,
    BT_FCC_TEST_MODE,
    BT_BQB_TEST_MODE,
    RF_MULTI_TEST_MODE,
};

static struct {
    int udp_recv_pid;
    u32 use_static_ipaddr_flag : 1;
    u32 net_app_init_flag : 1;
    u32 request_connect_flag : 1;
    u32 save_ssid_flag : 1;
    u32 mac_addr_succ_flag : 1;
    u32 udp_recv_test_exit_flag : 1;
    u32 rf_test_mode : 3;
    u32 reserved : 23;
    char active_ssid[33];
    char active_pwd[64];
    char pending_ssid[33];
    char pending_pwd[64];
    u8 active_ssid_len;
    u8 active_pwd_len;
    u8 pending_ssid_len;
    u8 pending_pwd_len;
    u16 boot_saved_retry_timer;
    u8 boot_saved_retry_count;
} wifi_app_hdl;

#define __this	(&wifi_app_hdl)

extern void airkiss_ssid_check(void);
extern void printf_buf(u8 *buf, u32 len);

#if defined CONFIG_BT_ENABLE
static u8 wifi_story_ble_module_started;
static u8 wifi_story_ble_timer_started;

static void wifi_story_ble_start_timeout(void *priv)
{
    static u8 ble_started;

    (void)priv;
    if (ble_started) {
        return;
    }
    ble_started = 1;

    extern void bt_ble_init(void);
    puts("[BLE] delayed bt_ble_init\n");
    bt_ble_init();
}

static void wifi_story_ble_start(void)
{
    if (!wifi_story_ble_module_started) {   //`标志位让bt_ble_module_init()` 只跑一次
        wifi_story_ble_module_started = 1;

        puts("[BLE] wifi_story_ble_module_init\n");
        bt_ble_module_init();    //蓝牙的基础环境初始化
    }

    if (!wifi_story_ble_timer_started) {//防止重复创建定时器
        if (sys_timeout_add_to_task("sys_timer", NULL, wifi_story_ble_start_timeout, 1500)) {
            wifi_story_ble_timer_started = 1;//1.5 秒后 由`"sys_timer"` 任务调用`wifi_story_ble_start_timeout()`
        } else {
            puts("[BLE] delayed start timer add fail\n");
        }
    }
}

static int wifi_story_ble_early_init(void)
{
    wifi_story_ble_start();
    return 0;
}
late_initcall(wifi_story_ble_early_init);
#endif

int __attribute__((weak)) wifi_force_set_lan_setting_info(void)
{
    return 0;
}

static char *wifi_prepare_active_sta_info_len(const char *ssid, u32 ssid_len,
        const char *pwd, u32 pwd_len)
{
    memset(__this->active_ssid, 0, sizeof(__this->active_ssid));
    memset(__this->active_pwd, 0, sizeof(__this->active_pwd));
    __this->active_ssid_len = 0;
    __this->active_pwd_len = 0;

    if (!ssid || !ssid_len) {
        puts("[WIFI] skip connect because ssid_len=0\n");
        return NULL;
    }

    if (ssid_len > WIFI_SSID_MAX_LEN || pwd_len > WIFI_PWD_MAX_LEN || (pwd_len && !pwd)) {
        printf("[WIFI] skip connect invalid len ssid_len=%d,pwd_len=%d\n", ssid_len, pwd_len);
        return NULL;
    }

    memcpy(__this->active_ssid, ssid, ssid_len);
    if (pwd_len) {
        memcpy(__this->active_pwd, pwd, pwd_len);
    }
    __this->active_ssid_len = ssid_len;
    __this->active_pwd_len = pwd_len;

    printf("[WIFI_CONNECT] prepared ssid=%s,len=%d,pwd_len=%d\n",
           __this->active_ssid, ssid_len, pwd_len);
    printf("[WIFI_CONNECT] ssid hex:\n");
    printf_buf((u8 *)__this->active_ssid, ssid_len);
    return __this->active_ssid;
}

static char *wifi_prepare_active_sta_info(const char *ssid, const char *pwd)
{
    return wifi_prepare_active_sta_info_len(ssid, ssid ? strlen(ssid) : 0,
                                            pwd, pwd ? strlen(pwd) : 0);
}
static void soft_ap_set_lan_setting_info(void)
{
    struct lan_setting lan_setting_info = {
        .WIRELESS_IP_ADDR0  = 192,
        .WIRELESS_IP_ADDR1  = 168,
        .WIRELESS_IP_ADDR2  = 0,
        .WIRELESS_IP_ADDR3  = 1,

        .WIRELESS_NETMASK0  = 255,
        .WIRELESS_NETMASK1  = 255,
        .WIRELESS_NETMASK2  = 255,
        .WIRELESS_NETMASK3  = 0,

        .WIRELESS_GATEWAY0  = 192,
        .WIRELESS_GATEWAY1  = 168,
        .WIRELESS_GATEWAY2  = 0,
        .WIRELESS_GATEWAY3  = 1,

        .SERVER_IPADDR1  = 192,
        .SERVER_IPADDR2  = 168,
        .SERVER_IPADDR3  = 0,
        .SERVER_IPADDR4  = 1,

        .CLIENT_IPADDR1  = 192,
        .CLIENT_IPADDR2  = 168,
        .CLIENT_IPADDR3  = 0,
        .CLIENT_IPADDR4  = 2,

        .SUB_NET_MASK1   = 255,
        .SUB_NET_MASK2   = 255,
        .SUB_NET_MASK3   = 255,
        .SUB_NET_MASK4   = 0,
    };

    net_set_lan_info_ext(&lan_setting_info, WIFI_NETIF);
}

#ifdef CONFIG_STATIC_IPADDR_ENABLE

struct sta_ip_info {
    char ssid[33];
    u32 ip;
    u32 gw;
    u32 netmask;
    u32 dns;
    u8 gw_mac[6];
    u8 local_mac[6];
    u8 chanel;
};

static void wifi_set_lan_setting_info(void)
{
    struct sta_ip_info  sta_ip_info;
    syscfg_read(VM_STA_IPADDR_INDEX, (char *) &sta_ip_info, sizeof(struct sta_ip_info));

    struct lan_setting lan_setting_info = {

        .WIRELESS_IP_ADDR0  = (u8)(sta_ip_info.ip >> 0),
        .WIRELESS_IP_ADDR1  = (u8)(sta_ip_info.ip >> 8),
        .WIRELESS_IP_ADDR2  = (u8)(sta_ip_info.ip >> 16),
        .WIRELESS_IP_ADDR3  = (u8)(sta_ip_info.ip >> 24),

        .WIRELESS_NETMASK0  = (u8)(sta_ip_info.netmask >> 0),
        .WIRELESS_NETMASK1  = (u8)(sta_ip_info.netmask >> 8),
        .WIRELESS_NETMASK2  = (u8)(sta_ip_info.netmask >> 16),
        .WIRELESS_NETMASK3  = (u8)(sta_ip_info.netmask >> 24),

        .WIRELESS_GATEWAY0   = (u8)(sta_ip_info.gw >> 0),
        .WIRELESS_GATEWAY1   = (u8)(sta_ip_info.gw >> 8),
        .WIRELESS_GATEWAY2   = (u8)(sta_ip_info.gw >> 16),
        .WIRELESS_GATEWAY3   = (u8)(sta_ip_info.gw >> 24),
    };

    net_set_lan_info(&lan_setting_info);
}

static int compare_dhcp_ipaddr(void)
{
    __this->use_static_ipaddr_flag = 0;

    int ret;
    u8 local_mac[6];
    u8 gw_mac[6];
    u8 sta_channel;
    struct sta_ip_info  sta_ip_info;
    struct netif_info netif_info;
    ret = syscfg_read(VM_STA_IPADDR_INDEX, (char *) &sta_ip_info, sizeof(struct sta_ip_info));

    if (ret < 0) {
        puts("compare_dhcp_ipaddr NO VM_STA_IPADDR_INDEX\r\n");
        return -1;
    }

    lwip_get_netif_info(1, &netif_info);

    struct wifi_mode_info info;
    info.mode = STA_MODE;
    wifi_get_mode_cur_info(&info);

    sta_channel = wifi_get_channel();
    wifi_get_bssid(gw_mac);
    wifi_get_mac(local_mac);

    if (!strcmp(info.ssid, sta_ip_info.ssid)
        && !memcmp(local_mac, sta_ip_info.local_mac, 6)
        && !memcmp(gw_mac, sta_ip_info.gw_mac, 6)
        /*&& sta_ip_info.gw==sta_ip_info.dns//如果路由器没接网�?没联�?每次连接都去重新获取DHCP*/
       ) {
        __this->use_static_ipaddr_flag = 1;
        puts("compare_dhcp_ipaddr Match\r\n");
        return 0;
    }

    printf("compare_dhcp_ipaddr not Match!!! [%s][%s],[0x%x,0x%x][0x%x,0x%x],[0x%x] \r\n", info.ssid, sta_ip_info.ssid, local_mac[0], local_mac[5], sta_ip_info.local_mac[0], sta_ip_info.local_mac[5], sta_ip_info.dns);

    return -1;
}

static void store_dhcp_ipaddr(void)
{
    struct sta_ip_info  sta_ip_info = {0};
    u8 sta_channel;
    u8 local_mac[6];
    u8 gw_mac[6];

    if (__this->use_static_ipaddr_flag) { //记忆IP匹配成功,不需要重新保�?        return;
    }

    struct netif_info netif_info;
    lwip_get_netif_info(1, &netif_info);

    struct wifi_mode_info info;
    info.mode = STA_MODE;
    wifi_get_mode_cur_info(&info);

    sta_channel = wifi_get_channel();
    wifi_get_mac(local_mac);
    wifi_get_bssid(gw_mac);

    strcpy(sta_ip_info.ssid, info.ssid);
    memcpy(sta_ip_info.gw_mac, gw_mac, 6);
    memcpy(sta_ip_info.local_mac, local_mac, 6);
    sta_ip_info.ip =  netif_info.ip;
    sta_ip_info.netmask =  netif_info.netmask;
    sta_ip_info.gw =  netif_info.gw;
    sta_ip_info.chanel = sta_channel;
    sta_ip_info.dns = *(u32 *)dns_getserver(0);

    syscfg_write(VM_STA_IPADDR_INDEX, (char *) &sta_ip_info, sizeof(struct sta_ip_info));

    puts("store_dhcp_ipaddr\r\n");
}

void dns_set_server(u32 *dnsserver)
{
    struct sta_ip_info  sta_ip_info;
    if (syscfg_read(VM_STA_IPADDR_INDEX, (char *) &sta_ip_info, sizeof(struct sta_ip_info)) < 0) {
        *dnsserver = 0;
    } else {
        *dnsserver = sta_ip_info.dns;
    }
}

#endif

#if defined CONFIG_MP_TEST_ENABLE

static void udp_recv_handler(void *socket_fd)
{
    static u32 sock_rcv_cnt;
    struct sockaddr_in remote_addr;
    socklen_t len = sizeof(remote_addr);
    int recv_len;
    u8 recv_buf[4];
    u32 start_time = 0;
    u32 debug_flag = 0;

    while (1) {
        if (__this->udp_recv_test_exit_flag) {
            return;
        }

        recv_len = sock_recvfrom(socket_fd, recv_buf, sizeof(recv_buf), 0, (struct sockaddr *)&remote_addr, &len);

        if (recv_len > 0) {

            if (start_time == 0) {
                start_time = timer_get_ms();
            }

            ++sock_rcv_cnt;
        }

        if (timer_get_ms() - start_time >= 30 * 1000) {
            if (debug_flag == 0) {
                debug_flag = 1;
                printf("\r\n\r\n STA MODE UDP RECV PKG CNT = %d\r\n\r\n", sock_rcv_cnt);
            }
        }
    }
}

static int udp_server_init(int port)
{
    static void *socket_fd;
    struct sockaddr_in local_addr = {0};

    local_addr.sin_family = AF_INET;
    local_addr.sin_addr.s_addr = htonl(INADDR_ANY);
    local_addr.sin_port = htons(port);

    socket_fd = sock_reg(AF_INET, SOCK_DGRAM, 0, NULL, NULL);
    if (socket_fd == NULL) {
        return -1;
    }

    if (sock_bind(socket_fd, (struct sockaddr *)&local_addr, sizeof(struct sockaddr))) {
        return -1;
    }

    sock_set_recv_timeout(socket_fd, 1000);

    if (thread_fork("udp_recv_handler", 6, 512, 0, &__this->udp_recv_pid, udp_recv_handler, socket_fd) != OS_NO_ERR) {
        return -1;
    }

    return 0;
}

#endif

#if IP_NAPT_EXT
/* #define INIT_MODE STA_MODE */
#define INIT_MODE AP_MODE
#define FORCE_DEFAULT_MODE 1
#define INIT_SSID "GJ0"
#define INIT_PWD  ""
#else
#define INIT_MODE STA_MODE
#define FORCE_DEFAULT_MODE 1
//#define INIT_SSID "13-205"
//#define INIT_PWD  "12345678"
#define INIT_SSID ""
#define INIT_PWD  ""
#endif
#define INIT_STORED_SSID (INIT_MODE==STA_MODE)//配置STA模式情况�?把默认配置SSID也存储起�? 以后即使保存过其他SSID,也不会覆盖丢�?使用连接最优信号SSID策略的情况下可以匹配连接
#define INIT_CONNECT_BEST_SSID 1 //配置如果啟動WIFI后在STA模式�? 是否挑选连接记忆过的信号最优WIFI

#undef INIT_STORED_SSID
#define INIT_STORED_SSID 0
#undef INIT_CONNECT_BEST_SSID
#define INIT_CONNECT_BEST_SSID 0

#define WIFI_FORCE_DEFAULT_MODE  FORCE_DEFAULT_MODE
#define WIFI_INIT_MODE  INIT_MODE
#define WIFI_INIT_SSID INIT_SSID
#define WIFI_INIT_PWD INIT_PWD
#define WIFI_INIT_CONNECT_BEST_SSID  INIT_CONNECT_BEST_SSID
#define WIFI_INIT_STORED_SSID  INIT_STORED_SSID

static void wifi_boot_saved_retry_stop(void)
{
    if (__this->boot_saved_retry_timer) {
        sys_timeout_del(__this->boot_saved_retry_timer);
        __this->boot_saved_retry_timer = 0;
    }
}

static void wifi_boot_saved_retry_cb(void *priv);

#define WIFI_BOOT_CONNECT_STARTED        0
#define WIFI_BOOT_WAIT_BLE_CONFIG        1
#define WIFI_BOOT_RETRY_NEEDED          -1


static void wifi_boot_saved_retry_schedule(void)
{
    wifi_boot_saved_retry_stop();
    if (__this->boot_saved_retry_count >= WIFI_BOOT_SAVED_RETRY_MAX) {
        puts("[WIFI_BOOT] saved wifi retry exhausted, keep ble config mode\n");
        return;
    }

    __this->boot_saved_retry_count++;
    __this->boot_saved_retry_timer = sys_timeout_add_to_task("app_core", NULL,
                                                             wifi_boot_saved_retry_cb,
                                                             WIFI_BOOT_SAVED_RETRY_MS);
    if (!__this->boot_saved_retry_timer) {
        puts("[WIFI_BOOT] saved wifi retry timer add fail\n");
    }
}

void wifi_return_sta_mode(void)
{
    char ssid[WIFI_SSID_MAX_LEN + 1] = {0};
    char pwd[WIFI_PWD_MAX_LEN + 1] = {0};
    char *active_ssid;

    if (!wifi_is_on()) {
        return;
    }

    if (!wifi_credentials_read(ssid, sizeof(ssid), pwd, sizeof(pwd))) {
        active_ssid = wifi_prepare_active_sta_info(ssid, pwd);
        if (!active_ssid) {
            puts("wifi_return_sta_mode: invalid saved ssid\n");
            return;
        }
        wifi_set_sta_connect_best_ssid(0);
        wifi_clear_scan_result();
        __this->save_ssid_flag = 0;
        printf("wifi_return_sta_mode: connect ble saved ssid=%s\n", __this->active_ssid);
        wifi_enter_sta_mode(active_ssid, __this->active_pwd);
        return;
    }

    int ret;
    struct wifi_mode_info info;
    info.mode = STA_MODE;
    ret = wifi_get_mode_stored_info(&info);
    if (ret) {//如果没保存过SSID
        info.ssid = WIFI_INIT_SSID;
        info.pwd = WIFI_INIT_PWD;
        if (!info.ssid || !info.ssid[0]) {
            puts("wifi_return_sta_mode: no stored ssid, wait config\n");
            return;
        }
    }
    wifi_clear_scan_result(); //根据扫描结果连接信号最优ssid之前先清除之前结�?防止之前最优信号的ssid已下�?    wifi_set_sta_connect_best_ssid(1);
    __this->save_ssid_flag = 0;
    active_ssid = wifi_prepare_active_sta_info(info.ssid, info.pwd);
    if (!active_ssid) {
        puts("wifi_return_sta_mode: skip empty ssid\n");
        return;
    }
    wifi_enter_sta_mode(active_ssid, __this->active_pwd);
}


static int wifi_connect_stored_sta_or_wait_config(void)
{
    char ssid[33] = {0};
    char pwd[64] = {0};
    char *active_ssid;
    struct wifi_mode_info info;

    if (!wifi_credentials_read(ssid, sizeof(ssid), pwd, sizeof(pwd))) {
        active_ssid = wifi_prepare_active_sta_info(ssid, pwd);
        if (!active_ssid) {
            puts("wifi boot: saved ssid invalid, wait ble config\n");
            return WIFI_BOOT_WAIT_BLE_CONFIG;
        }
        printf("[WIFI_BOOT] found saved wifi: ssid=%s,len=%d\n", ssid, strlen(ssid));
        wifi_boot_saved_retry_stop();
        __this->boot_saved_retry_count = 0;
        wifi_set_sta_connect_best_ssid(0);
        wifi_clear_scan_result();
        __this->request_connect_flag = 1;
        __this->save_ssid_flag = 0;
        printf("[WIFI_CONNECT] enter_sta ssid=%s,len=%d,pwd_len=%d,save=0\n",
               active_ssid, strlen(active_ssid), strlen(__this->active_pwd));
        wifi_enter_sta_mode(active_ssid, __this->active_pwd);//连接路由器，后面还需要等待 Wi-Fi 驱动事件
        return WIFI_BOOT_CONNECT_STARTED;
    }

    memset(&info, 0, sizeof(info));
    info.mode = STA_MODE;
    if (!wifi_get_mode_stored_info(&info) && info.ssid && info.ssid[0]) {
        active_ssid = wifi_prepare_active_sta_info(info.ssid, info.pwd);
        if (!active_ssid) {
            puts("[WIFI_BOOT] sdk saved ssid invalid, wait ble config\n");
            return WIFI_BOOT_WAIT_BLE_CONFIG;
        }
        printf("[WIFI_BOOT] found sdk saved wifi: ssid=%s,len=%d\n",
               active_ssid, strlen(active_ssid));
        wifi_boot_saved_retry_stop();
        __this->boot_saved_retry_count = 0;
        wifi_set_sta_connect_best_ssid(0);
        wifi_clear_scan_result();
        __this->request_connect_flag = 1;
        __this->save_ssid_flag = 0;
        printf("[WIFI_CONNECT] enter_sta ssid=%s,len=%d,pwd_len=%d,save=0\n",
               active_ssid, strlen(active_ssid), strlen(__this->active_pwd));
        wifi_enter_sta_mode(active_ssid, __this->active_pwd);
        return WIFI_BOOT_CONNECT_STARTED;
    }

    puts("[WIFI_BOOT] no saved wifi, wait ble config\n");
    return WIFI_BOOT_WAIT_BLE_CONFIG;
}

static void wifi_boot_saved_retry_cb(void *priv)
{
    struct wifi_mode_info info;

    (void)priv;
    __this->boot_saved_retry_timer = 0;

    if (!wifi_is_on() || __this->request_connect_flag) {
        return;
    }

    memset(&info, 0, sizeof(info));
    info.mode = NONE_MODE;
    wifi_get_mode_cur_info(&info);
    if (info.mode != NONE_MODE) {
        printf("[WIFI_BOOT] retry skip, mode=%d\n", info.mode);
        return;
    }

    printf("[WIFI_BOOT] retry saved wifi %d/%d\n",
           __this->boot_saved_retry_count, WIFI_BOOT_SAVED_RETRY_MAX);
    if (wifi_connect_stored_sta_or_wait_config() == WIFI_BOOT_RETRY_NEEDED) {
        wifi_boot_saved_retry_schedule();
    }
}

static int wifi_is_in_smp_cfg_mode(void)
{
    struct wifi_mode_info info;
    info.mode = NONE_MODE;
    wifi_get_mode_cur_info(&info);
    return info.mode == SMP_CFG_MODE;
}

static void wifi_sta_save_ssid(void)
{
    if (__this->save_ssid_flag) {
        __this->save_ssid_flag = 0;

        if (__this->pending_ssid_len) {
            wifi_credentials_save(__this->pending_ssid, __this->pending_ssid_len,
                                          __this->pending_pwd, __this->pending_pwd_len);
            memset(__this->pending_ssid, 0, sizeof(__this->pending_ssid));
            memset(__this->pending_pwd, 0, sizeof(__this->pending_pwd));
            __this->pending_ssid_len = 0;
            __this->pending_pwd_len = 0;
            return;
        }

        struct wifi_mode_info info;
        info.mode = STA_MODE;
        wifi_get_mode_cur_info(&info);
        wifi_credentials_save(info.ssid, info.ssid ? strlen(info.ssid) : 0,
                              info.pwd, info.pwd ? strlen(info.pwd) : 0);
    }
}

#ifdef CONFIG_ELINK_QLINK_NET_CFG
extern u8 elink_qlink_is_start(void);
extern u8 elink_qlink_is_start_reset(void);
static u8 elink_find_hide_ssid = 0;

u8 is_elink_find_hid_ssid(void)
{
    return elink_find_hide_ssid;
}

u8 is_elink_find_hid_ssid_reset(void)
{
    elink_find_hide_ssid = 0;
    return elink_find_hide_ssid;
}

void elink_qlink_timeout(void)
{
    struct sys_event net;
    net.arg = "net";
    net.event = NET_EVENT_SMP_CFG_TIMEOUT;
    net_event_notify(NET_EVENT_FROM_USER, &net);
}

int is_chinaNet_qlink(void)
{
    struct cfg_info info = {0};
    if (elink_qlink_is_start()) {
        struct wifi_mode_info info;
        info.mode = STA_MODE;
        wifi_get_mode_cur_info(&info);
        if (0 == strcmp("ChinaNet-QLINK", info.ssid)) {
            elink_find_hide_ssid = 1;
            elink_qlink_is_start_reset();
            extern int elink_qlink_task(void);
            elink_qlink_task();
            return 0;
        }
    }
    return -1;
}
#endif


static int wifi_event_callback(void *network_ctx, enum WIFI_EVENT event)
{
    int ret = 0;
    struct net_event net = {0};

    switch (event) {

    case WIFI_EVENT_MODULE_INIT:
        struct wifi_store_info wifi_default_mode_parm;
        memset(&wifi_default_mode_parm, 0, sizeof(struct wifi_store_info));

#if defined CONFIG_READ_RF_PARAM_FROM_CFGTOOL_ENABLE && defined CONFIG_MP_TEST_ENABLE
        u8 tmp[5] = {0};
        int err = syscfg_read(CFG_WIFI_TEST_CFG_ID, tmp, sizeof(tmp));

        if (err == sizeof(tmp) && tmp[0] > RF_TEST_CLOSE && tmp[0] <= WIFI_AP_TEST_MODE) {
            char ssid[33] = {0};
            char pwd[65] = {0};
            syscfg_read(CFG_WIFI_SSID_ID, ssid, sizeof(ssid) - 1);
            syscfg_read(CFG_WIFI_PWD_ID, pwd, sizeof(pwd) - 1);

            __this->rf_test_mode = tmp[0];

            if (tmp[0] == WIFI_MP_TEST_MODE) {
                wifi_default_mode_parm.mode = MP_TEST_MODE;
            } else if (tmp[0] == WIFI_STA_TEST_MODE) {
                wifi_default_mode_parm.mode = STA_MODE;
            } else if (tmp[0] == WIFI_AP_TEST_MODE) {
                wifi_default_mode_parm.mode = AP_MODE;
            }
            if (wifi_default_mode_parm.mode <= AP_MODE) {
                strncpy((char *)wifi_default_mode_parm.ssid[wifi_default_mode_parm.mode - STA_MODE], ssid, sizeof(wifi_default_mode_parm.ssid[wifi_default_mode_parm.mode - STA_MODE]) - 1);
                strncpy((char *)wifi_default_mode_parm.pwd[wifi_default_mode_parm.mode - STA_MODE], pwd, sizeof(wifi_default_mode_parm.pwd[wifi_default_mode_parm.mode - STA_MODE]) - 1);
            }
            wifi_set_default_mode(&wifi_default_mode_parm, 1, 0);
            break;
        }
#endif

#if WIFI_INIT_MODE == AP_MODE
        soft_ap_set_lan_setting_info();
#endif

        __this->rf_test_mode = RF_TEST_CLOSE;

        u8 wait_ble_cfg_mode = 0;

        wifi_default_mode_parm.mode = WIFI_INIT_MODE;
        if (wifi_default_mode_parm.mode == STA_MODE && !WIFI_INIT_SSID[0]) {
            puts("[WIFI_BOOT] default ssid empty, start in smp cfg mode\n");
            wifi_default_mode_parm.mode = SMP_CFG_MODE;
            wait_ble_cfg_mode = 1;
        }
        if (wifi_default_mode_parm.mode == AP_MODE || wifi_default_mode_parm.mode == STA_MODE) {
            u8 mode_index = wifi_default_mode_parm.mode - STA_MODE;
            u32 ssid_len = strlen(WIFI_INIT_SSID);
            u32 pwd_len = strlen(WIFI_INIT_PWD);

            if (ssid_len >= sizeof(wifi_default_mode_parm.ssid[mode_index])) {
                ssid_len = sizeof(wifi_default_mode_parm.ssid[mode_index]) - 1;
            }
            if (pwd_len >= sizeof(wifi_default_mode_parm.pwd[mode_index])) {
                pwd_len = sizeof(wifi_default_mode_parm.pwd[mode_index]) - 1;
            }
            memcpy((char *)wifi_default_mode_parm.ssid[mode_index], WIFI_INIT_SSID, ssid_len);
            memcpy((char *)wifi_default_mode_parm.pwd[mode_index], WIFI_INIT_PWD, pwd_len);
        }
        wifi_default_mode_parm.connect_best_network = wait_ble_cfg_mode ? 0 : WIFI_INIT_CONNECT_BEST_SSID;
        wifi_set_default_mode(&wifi_default_mode_parm, WIFI_FORCE_DEFAULT_MODE, WIFI_INIT_STORED_SSID);

#ifdef CONFIG_WIFIBOX_ENABLE
        wifi_freq_adjust();
#endif
        break;

    case WIFI_EVENT_MODULE_START:
        puts("|network_user_callback->WIFI_EVENT_MODULE_START\n");

#if defined CONFIG_READ_RF_PARAM_FROM_CFGTOOL_ENABLE
        extern u8 get_rf_analog_gain(void);
        extern void wifi_set_pwr(unsigned char pwr_sel);
        wifi_set_pwr(get_rf_analog_gain());
#endif

#if (defined(CONFIG_WIFI_ENABLE) && defined(WB_ASSIST_ENABLE))
        int wifibox_client_init(void);
        wifibox_client_init();
#endif

        struct wifi_mode_info info;
        info.mode = NONE_MODE;
        wifi_get_mode_cur_info(&info);//查询工作模式
        if (info.mode == SMP_CFG_MODE) {
            int boot_ret;
            __this->boot_saved_retry_count = 0;
            boot_ret = wifi_connect_stored_sta_or_wait_config();
            if (boot_ret == WIFI_BOOT_RETRY_NEEDED) {
                wifi_boot_saved_retry_schedule();
            } else if (boot_ret == WIFI_BOOT_WAIT_BLE_CONFIG) {
                wifi_set_smp_cfg_just_monitor_mode(1);
                net.arg = "net";
                net.event = NET_EVENT_SMP_CFG_FIRST;
                net_event_notify(NET_EVENT_FROM_USER, &net);
            }
        } else if (info.mode == NONE_MODE) {
            __this->boot_saved_retry_count = 0;
            if (wifi_connect_stored_sta_or_wait_config() == WIFI_BOOT_RETRY_NEEDED) {
                wifi_boot_saved_retry_schedule();
            }
        }
#if 1
        u32  tx_rate_control_tab = // ???????????,??????
            0
            | BIT(0) //0:CCK 1M
            | BIT(1) //1:CCK 2M
            | BIT(2) //2:CCK 5.5M
            | BIT(3) //3:OFDM 6M
            | BIT(4) //4:MCS0/7.2M
            | BIT(5) //5:OFDM 9M
            | BIT(6) //6:CCK 11M
            | BIT(7) //7:OFDM 12M
            | BIT(8) //8:MCS1/14.4M
            | BIT(9) //9:OFDM 18M
            | BIT(10) //10:MCS2/21.7M
            | BIT(11) //11:OFDM 24M
            | BIT(12) //12:MCS3/28.9M
            | BIT(13) //13:OFDM 36M
            | BIT(14) //14:MCS4/43.3M
            | BIT(15) //15:OFDM 48M
            | BIT(16) //16:OFDM 54M
            | BIT(17) //17:MCS5/57.8M
            | BIT(18) //18:MCS6/65.0M
            | BIT(19) //19:MCS7/72.2M
            ;
        wifi_set_tx_rate_control_tab(tx_rate_control_tab);
#endif
        break;

    case WIFI_EVENT_MODULE_STOP:
        puts("|network_user_callback->WIFI_EVENT_MODULE_STOP\n");
        break;

    case WIFI_EVENT_AP_START:
        puts("|network_user_callback->WIFI_EVENT_AP_START\n");
#if defined CONFIG_MP_TEST_ENABLE
        __this->udp_recv_test_exit_flag = 0;
        if (__this->rf_test_mode == WIFI_AP_TEST_MODE) {
            udp_server_init(30136);
        }
#endif
        break;

    case WIFI_EVENT_AP_STOP:
        puts("|network_user_callback->WIFI_EVENT_AP_STOP\n");
#if defined CONFIG_MP_TEST_ENABLE
        __this->udp_recv_test_exit_flag = 1;
        thread_kill(&__this->udp_recv_pid, KILL_WAIT);
#endif
        break;

    case WIFI_EVENT_STA_START:
        puts("|network_user_callback->WIFI_EVENT_STA_START\n");
#if defined CONFIG_MP_TEST_ENABLE
        __this->udp_recv_test_exit_flag = 0;
        if (__this->rf_test_mode == WIFI_STA_TEST_MODE) {
            udp_server_init(30136);
        }
#endif
        break;

    case WIFI_EVENT_MODULE_START_ERR:
        puts("|network_user_callback->WIFI_EVENT_MODULE_START_ERR\n");
        break;

    case WIFI_EVENT_STA_STOP:
        puts("|network_user_callback->WIFI_EVENT_STA_STOP\n");
#if defined CONFIG_MP_TEST_ENABLE
        __this->udp_recv_test_exit_flag = 1;
        thread_kill(&__this->udp_recv_pid, KILL_WAIT);
#endif
        break;

    case WIFI_EVENT_STA_SCAN_COMPLETED:
        puts("|network_user_callback->WIFI_STA_SCAN_COMPLETED\n");
#ifdef CONFIG_AIRKISS_NET_CFG
        airkiss_ssid_check();
#endif
        break;

    case WIFI_EVENT_STA_CONNECT_SUCC:
        printf("|network_user_callback->WIFI_STA_CONNECT_SUCC,CH=%d\r\n", wifi_get_channel());

        /* wifi_rxfilter_cfg(3); */

        if (wifi_force_set_lan_setting_info()) {
            ret = 1;
        } else {
#ifdef CONFIG_STATIC_IPADDR_ENABLE
            if (0 == compare_dhcp_ipaddr()) {
                wifi_set_lan_setting_info();
                ret = 1;
            }
#endif
        }
        break;

    case WIFI_EVENT_MP_TEST_START:
        puts("|network_user_callback->WIFI_EVENT_MP_TEST_START\n");
        break;

    case WIFI_EVENT_MP_TEST_STOP:
        puts("|network_user_callback->WIFI_EVENT_MP_TEST_STOP\n");
        break;

    case WIFI_EVENT_STA_CONNECT_TIMEOUT_NOT_FOUND_SSID:
        puts("|network_user_callback->WIFI_STA_CONNECT_TIMEOUT_NOT_FOUND_SSID\n");
        net.arg = "net";
        net.event = NET_CONNECT_TIMEOUT_NOT_FOUND_SSID;
        net_event_notify(NET_EVENT_FROM_USER, &net);
        break;

    case WIFI_EVENT_STA_CONNECT_ASSOCIAT_FAIL:
        puts("|network_user_callback->WIFI_STA_CONNECT_ASSOCIAT_FAIL\n");
        net.arg = "net";
        net.event = NET_CONNECT_ASSOCIAT_FAIL;
        net_event_notify(NET_EVENT_FROM_USER, &net);
        break;

    case WIFI_EVENT_STA_CONNECT_ASSOCIAT_TIMEOUT:
        puts("|network_user_callback->WIFI_STA_CONNECT_ASSOCIAT_TIMEOUT .....\n");
        break;

    case WIFI_EVENT_STA_NETWORK_STACK_DHCP_SUCC:
        puts("|network_user_callback->WIFI_EVENT_STA_NETWPRK_STACK_DHCP_SUCC\n");
        {
            struct wifi_mode_info info;
            struct netif_info netif_info;
            char ip_buf[16];
            char gw_buf[16];

            memset(&info, 0, sizeof(info));
            info.mode = STA_MODE;
            wifi_get_mode_cur_info(&info);

            memset(&netif_info, 0, sizeof(netif_info));
            lwip_get_netif_info(1, &netif_info);

            printf("wifi sta ready: ssid=%s, ip=%s, gw=%s\n",
                   info.ssid,
                   inet_ntoa_r(netif_info.ip, ip_buf, sizeof(ip_buf)),
                   inet_ntoa_r(netif_info.gw, gw_buf, sizeof(gw_buf)));
        }

#if defined CONFIG_MP_TEST_ENABLE
        if (__this->rf_test_mode == WIFI_STA_TEST_MODE) {
            __this->request_connect_flag = 0;
            break;
        }
#endif
        wifi_sta_save_ssid();
        wifi_boot_saved_retry_stop();
        __this->boot_saved_retry_count = 0;

        config_network_broadcast();

#ifdef CONFIG_ASSIGN_MACADDR_ENABLE
        if (!is_server_assign_macaddr_ok()) { //如果使用服务器分配MAC地址的情�?需要确认MAC地址有效才发送连接成功事件到APP�?否则先访问服务器分配mac地址
            server_assign_macaddr(wifi_return_sta_mode);
            break;
        }
        __this->mac_addr_succ_flag = 1;
#endif

#ifdef CONFIG_FTP_SERVER_ENABLE
        void ftpd_server_init(const char *user, const char *pass, const char *ota_name, int fifo_size);
        ftpd_server_init("FTPX", "12345678", "update-ota.ufw", 4096);
#endif
#ifdef CONFIG_HTTP_SERVER_ENABLE
        int http_get_server_init(unsigned short port);
        http_get_server_init(80);
#endif
#ifdef CONFIG_STATIC_IPADDR_ENABLE
        store_dhcp_ipaddr();
#endif

#ifdef CONFIG_ELINK_QLINK_NET_CFG
        int ret = is_chinaNet_qlink();
        if (ret == 0) {
            break;
        }
#endif

#ifdef CONFIG_VOLC_LLM_ENABLE
        int VolcEngineRTCDemo();
        thread_fork("Volc_demo", 4, 3 * 1024, 0, 0, VolcEngineRTCDemo, NULL);
#endif

#ifdef CONFIG_ONESDK_LLM_ENABLE
        int realtime_demo();
        thread_fork("realtime_demo", 4, 5 * 1024, 0, 0, realtime_demo, NULL);
#endif

#ifdef CONFIG_TWETALK_ENABLE
        // 联网成功�?初始化twetlak
        extern int start_tc_iot_twetalk(void);
        start_tc_iot_twetalk();
#endif

#if CONFIG_VOICE_WS_CLIENT_ENABLE
        websocket_client_start();
        websocket_client_dump_info();
#endif
        wifi_set_sta_connect_best_ssid(0);
        __this->request_connect_flag = 0;

        net.arg = "net";
        net.event = NET_EVENT_CONNECTED;
        net_event_notify(NET_EVENT_FROM_USER, &net);
        break;

    case WIFI_EVENT_STA_DISCONNECT:
        puts("|network_user_callback->WIFI_STA_DISCONNECT\n");

        /*wifi_rxfilter_cfg(0);*/

#ifdef CONFIG_ASSIGN_MACADDR_ENABLE
        if (!__this->mac_addr_succ_flag) {
            break;
        }
#endif
        net.arg = "net";
        net.event = NET_EVENT_DISCONNECTED;
        net_event_notify(NET_EVENT_FROM_USER, &net);

        if (!wifi_is_in_smp_cfg_mode() && !__this->request_connect_flag) {
            memset(&net, 0, sizeof(net));
            net.arg = "net";
            net.event = NET_EVENT_DISCONNECTED_AND_REQ_CONNECT;
            net_event_notify(NET_EVENT_FROM_USER, &net);
        }
#ifdef CONFIG_HTTP_SERVER_ENABLE
        void http_get_server_uninit(void);
        http_get_server_uninit();
#endif
#if CONFIG_VOICE_WS_CLIENT_ENABLE
        websocket_client_stop();
#endif
        break;

    case WIFI_EVENT_STA_NETWORK_STACK_DHCP_TIMEOUT:
        puts("|network_user_callback->WIFI_EVENT_STA_NETWPRK_STACK_DHCP_TIMEOUT\n");
        break;

    case WIFI_EVENT_P2P_START:
        puts("|network_user_callback->WIFI_EVENT_P2P_START\n");
        break;

    case WIFI_EVENT_P2P_STOP:
        puts("|network_user_callback->WIFI_EVENT_P2P_STOP\n");
        break;

    case WIFI_EVENT_P2P_GC_DISCONNECTED:
        puts("|network_user_callback->WIFI_EVENT_P2P_GC_DISCONNECTED\n");
        break;

    case WIFI_EVENT_P2P_GC_NETWORK_STACK_DHCP_SUCC:
        puts("|network_user_callback->WIFI_EVENT_P2P_GC_NETWORK_STACK_DHCP_SUCC\n");
        break;

    case WIFI_EVENT_P2P_GC_NETWORK_STACK_DHCP_TIMEOUT:
        puts("|network_user_callback->WIFI_EVENT_P2P_GC_NETWORK_STACK_DHCP_TIMEOUT\n");
        break;

    case WIFI_EVENT_SMP_CFG_START:
        puts("|network_user_callback->WIFI_EVENT_SMP_CFG_START\n");
        break;

    case WIFI_EVENT_SMP_CFG_STOP:
        puts("|network_user_callback->WIFI_EVENT_SMP_CFG_STOP\n");
        break;

    case WIFI_EVENT_SMP_CFG_TIMEOUT:
        puts("|network_user_callback->WIFI_EVENT_SMP_CFG_TIMEOUT\n");
        net.arg = "net";
        net.event = NET_EVENT_SMP_CFG_TIMEOUT;
        net_event_notify(NET_EVENT_FROM_USER, &net);
        break;

    case WIFI_EVENT_SMP_CFG_COMPLETED:
        puts("|network_user_callback->WIFI_EVENT_SMP_CFG_COMPLETED\n");
        net.arg = "net";
        net.event = NET_SMP_CFG_COMPLETED;
        net_event_notify(NET_EVENT_FROM_USER, &net);
        break;

    case WIFI_EVENT_PM_SUSPEND:
        puts("|network_user_callback->WIFI_EVENT_PM_SUSPEND\n");
        break;

    case WIFI_EVENT_PM_RESUME:
        puts("|network_user_callback->WIFI_EVENT_PM_RESUME\n");
        break;

    case WIFI_EVENT_AP_ON_ASSOC:
        ;
        struct eth_addr *hwaddr = (struct eth_addr *)network_ctx;
        printf("WIFI_EVENT_AP_ON_ASSOC hwaddr = %02x:%02x:%02x:%02x:%02x:%02x \r\n\r\n",
               hwaddr->addr[0], hwaddr->addr[1], hwaddr->addr[2], hwaddr->addr[3], hwaddr->addr[4], hwaddr->addr[5]);
#if IP_NAPT_EXT
        extern void check_dhcps_client_ipaddr(u8 * hwaddr);
        check_dhcps_client_ipaddr(hwaddr->addr);
#endif
        break;

    case WIFI_EVENT_AP_ON_DISCONNECTED:
        hwaddr = (struct eth_addr *)network_ctx;
        printf("WIFI_EVENT_AP_ON_DISCONNECTED hwaddr = %02x:%02x:%02x:%02x:%02x:%02x \r\n\r\n",
               hwaddr->addr[0], hwaddr->addr[1], hwaddr->addr[2], hwaddr->addr[3], hwaddr->addr[4], hwaddr->addr[5]);
        break;
    case WIFI_EVENT_STA_IP_GOT_IPV6_SUCC:
        printf("network_user_callback->WIFI_EVENT_STA_IP_GOT_IPV6_SUCC");
        break;

    default:
        break;
    }

    return ret;
}

static void net_app_init(void)
{
    if (__this->net_app_init_flag) {
        return;
    }
    __this->net_app_init_flag = 1;

#ifdef CONFIG_IPERF_ENABLE
//网络测试工具，使用iperf
    extern void iperf_test(void);
    iperf_test();
#endif

#if defined CONFIG_ALI_SDK_ENABLE && defined CONFIG_ALL_ADC_CHANNEL_OPEN_ENABLE
    extern void set_ag_rec_sample_source(const char *sample_source);
    extern void set_ag_rec_channel_bit_map(u8 channel_bit_map);
    set_ag_rec_sample_source(CONFIG_AUDIO_ENC_SAMPLE_SOURCE == AUDIO_ENC_SAMPLE_SOURCE_PLNK0 ? "plnk0" : "mic");
    set_ag_rec_channel_bit_map(BIT(CONFIG_AISP_MIC0_ADC_CHANNEL));
#endif

#if defined CONFIG_TVS_SDK_ENABLE && defined CONFIG_ALL_ADC_CHANNEL_OPEN_ENABLE
    extern void set_tvs_rec_sample_source(const char *sample_source);
    extern void set_tvs_rec_channel_bit_map(u8 channel_bit_map);
    set_tvs_rec_sample_source(CONFIG_AUDIO_ENC_SAMPLE_SOURCE == AUDIO_ENC_SAMPLE_SOURCE_PLNK0 ? "plnk0" : "mic");
    set_tvs_rec_channel_bit_map(BIT(CONFIG_AISP_MIC0_ADC_CHANNEL));
#endif
}

static void net_app_uninit(void)
{
}

void wifi_and_network_on(void)
{
    if (wifi_is_on()) {
        return;
    }
    wifi_on();
    net_app_init();
}

void wifi_and_network_off(void)
{
    if (wifi_is_on() == 0) {
        return;
    }
    net_app_uninit();

    wifi_off();
}

void wifi_sta_connect_len(char *ssid, u8 ssid_len, char *pwd, u8 pwd_len, char save)
{
    char *active_ssid;

    printf("wifi_sta_connect_len: ssid=%s, ssid_len=%d, pwd_len=%d, save=%d\n",
           ssid ? ssid : "(null)", ssid_len, pwd_len, save);
    wifi_boot_saved_retry_stop();
    __this->boot_saved_retry_count = 0;
    active_ssid = wifi_prepare_active_sta_info_len(ssid, ssid_len, pwd, pwd_len);
    if (!active_ssid) {
        puts("wifi_sta_connect_len: invalid ssid\n");
        return;
    }

    wifi_set_sta_connect_best_ssid(0);
    wifi_clear_scan_result();

    if (save) {
        memset(__this->pending_ssid, 0, sizeof(__this->pending_ssid));
        memset(__this->pending_pwd, 0, sizeof(__this->pending_pwd));
        memcpy(__this->pending_ssid, __this->active_ssid, __this->active_ssid_len);
        memcpy(__this->pending_pwd, __this->active_pwd, __this->active_pwd_len);
        __this->pending_ssid_len = __this->active_ssid_len;
        __this->pending_pwd_len = __this->active_pwd_len;
        __this->save_ssid_flag = __this->pending_ssid_len ? 1 : 0;
    } else {
        __this->pending_ssid_len = 0;
        __this->pending_pwd_len = 0;
        __this->save_ssid_flag = 0;
    }

    __this->request_connect_flag = 1;

    printf("[WIFI_CONNECT] enter_sta ssid=%s,len=%d,pwd_len=%d,save=%d\n",
           active_ssid, __this->active_ssid_len, __this->active_pwd_len, save);
    wifi_enter_sta_mode(active_ssid, __this->active_pwd);
#if defined CONFIG_BT_ENABLE
    void switch_rf_coexistence_config_table(u8 index);
    switch_rf_coexistence_config_table(get_rf_coexistence_config_index());
#endif
}

void wifi_sta_connect(char *ssid, char *pwd, char save)
{
    wifi_sta_connect_len(ssid, ssid ? strlen(ssid) : 0,
                         pwd, pwd ? strlen(pwd) : 0, save);
}
int get_wifi_scan_ssid_info(struct wifi_scan_ssid_info **ssid_info)
{
    struct wifi_scan_ssid_info *sta_ssid_info;
    u32 sta_ssid_num = 0;
    sta_ssid_info = wifi_get_scan_result(&sta_ssid_num);
    wifi_clear_scan_result();

    for (u32 i = 0; i < sta_ssid_num; i++) {
        printf("find scan ssid = [%s]\r\n", sta_ssid_info[i].ssid);
    }

    *ssid_info = sta_ssid_info;
    return sta_ssid_num;
}

static void wifi_app_task(void *priv)  //???create wifi ???
{
    wifi_set_store_ssid_cnt(NETWORK_SSID_INFO_CNT);

#ifdef CONFIG_DUER_SDK_ENABLE
    u8 airkiss_aes_key[16] = {
        0x65, 0x31, 0x63, 0x33, 0x36, 0x31, 0x63, 0x63,
        0x32, 0x39, 0x65, 0x34, 0x33, 0x66, 0x62, 0x38
    };
    wifi_set_airkiss_key(airkiss_aes_key);
#endif

#if 0
    wifi_set_smp_cfg_scan_all_channel(1);
    wifi_set_smp_cfg_airkiss_recv_ssid(1);
#endif

#ifdef CONFIG_WIFIBOX_ENABLE
    set_wbcp_mode(WB_CLIENT_MODE);
    wifi_set_frame_cb(wbcp_rx_frame_cb, NULL);
#endif

    wifi_set_sta_connect_timeout(CONNECT_TIMEOUT_SEC);

    wifi_set_event_callback(wifi_event_callback);
#if defined CONFIG_BT_ENABLE
    wifi_story_ble_start();
#endif
#if !IP_NAPT_EXT
    wifi_and_network_on();
#endif

#if defined CONFIG_WIFI_IDLE_RESUME_BASEBAND_ENABLE && CONFIG_BLE_MESH_ENABLE
    void wf_low_power_set_sleep_window(u32 ms);
    wf_low_power_set_sleep_window(500);
#endif
}

#ifdef CONFIG_WIFI_ENABLE
static int wireless_net_init(void)
{
    puts("wireless_net_init \n\n");
    return thread_fork("wifi_app_task", 10, 1792, 0, 0, wifi_app_task, NULL);//把“任务创建结果”直接返回。而不是返回任务执行完的结果
}
late_initcall(wireless_net_init);
#endif

#include "asm/power_interface.h"

#if !defined CONFIG_WIFI_IDLE_RESUME_BASEBAND_ENABLE && TCFG_LOWPOWER_LOWPOWER_SEL == 0
void wf_low_power_request(void *priv, u32 usec)
{

}
#endif

const char *get_root_path(void)
{
    return CONFIG_ROOT_PATH;
}

#endif
