/*********************************************************************************************
    *   Filename        : le_server_module.c

    *   Description     :

    *   Author          :

    *   Email           : zh-jieli.com

    *   Last modifiled  : 2017-01-17 11:14

    *   Copyright:(c)JIELI  2011-2016  @ , All Rights Reserved.
*********************************************************************************************/

// *****************************************************************************
/* EXAMPLE_START(le_counter): LE Peripheral - Heartbeat Counter over GATT
 *
 * @text All newer operating systems provide GATT Client functionality.
 * The LE Counter examples demonstrates how to specify a minimal GATT Database
 * with a custom GATT Service and a custom Characteristic that sends periodic
 * notifications.
 */
// *****************************************************************************
#include "system/app_core.h"
#include "system/includes.h"
#include "event/net_event.h"
#include "app_config.h"

#include "btstack/btstack_task.h"
#include "btstack/bluetooth.h"
#include "btcontroller_modules.h"
#include "bt_common.h"
#include "system/wait.h"
#include "third_party/common/ble_user.h"
#include "le_net_cfg.h"
#include "le_common.h"

#if defined(CONFIG_BLUE_BLE_TLV_ENABLE) && CONFIG_BLUE_BLE_TLV_ENABLE
#include "ble_tlv.h"
#include "r60abd1.h"
#include "wifi/wifi_connect.h"
#include "wifi/wifi_def.h"
#include "wifi_credentials.h"
#include "lwip.h"
#include "lwip/sockets.h"
static void bl_stop_continuous_send(void);
static u8 bl_notify_ae82_enabled;
static u8 bl_notify_radar_stream_enabled;
static u8 bl_notify_radar_status_enabled;
static u8 bl_ble_connected;
#endif

#if (TCFG_BLE_DEMO_SELECT == DEF_BLE_DEMO_NET_CFG)

#define TEST_SEND_HANDLE_VAL         ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE

#if 1
extern void printf_buf(u8 *buf, u32 len);
#define log_info          printf
#define log_info_hexdump  printf_buf
#else
#define log_info(...)
#define log_info_hexdump(...)
#endif

/* #define LOG_TAG_CONST       BT_BLE */
/* #define LOG_TAG             "[LE_S_DEMO]" */
/* #define LOG_ERROR_ENABLE */
/* #define LOG_DEBUG_ENABLE */
/* #define LOG_INFO_ENABLE */
/* #define LOG_DUMP_ENABLE */
/* #define LOG_CLI_ENABLE */
/* #include "debug.h" */

//------
#define ATT_LOCAL_PAYLOAD_SIZE    (128)                   //note: need >= 20
#define ATT_SEND_CBUF_SIZE        (512)                   //note: need >= 20,缂撳瓨澶у皬锛屽彲淇敼
#define ATT_RAM_BUFSIZE           (ATT_CTRL_BLOCK_SIZE + ATT_LOCAL_PAYLOAD_SIZE + ATT_SEND_CBUF_SIZE)                   //note:
static u8 att_ram_buffer[ATT_RAM_BUFSIZE] __attribute__((aligned(4)));
//---------------

//---------------
#define ADV_INTERVAL_MIN          (160)

static volatile hci_con_handle_t con_handle;
static void ble_module_enable(u8 en);

//杩炴帴鍙傛暟璁剧疆
static const uint8_t connection_update_enable = 1; ///0--disable, 1--enable
static uint8_t connection_update_cnt = 0; //
static const struct conn_update_param_t connection_param_table[] = {
    {16, 24, 10, 600},//11
    {12, 28, 10, 600},//3.7
    {8,  20, 10, 600},
    /* {12, 28, 4, 600},//3.7 */
    /* {12, 24, 30, 600},//3.05 */
};
#define CONN_PARAM_TABLE_CNT      (sizeof(connection_param_table)/sizeof(struct conn_update_param_t))

// 骞挎挱鍖呭唴瀹?/* static u8 adv_data[ADV_RSP_PACKET_MAX];//max is 31 */
// scan_rsp 鍐呭
/* static u8 scan_rsp_data[ADV_RSP_PACKET_MAX];//max is 31 */

#if (ATT_RAM_BUFSIZE < 64)
#error "adv_data & rsp_data buffer error!!!!!!!!!!!!"
#endif

#define adv_data       &att_ram_buffer[0]
#define scan_rsp_data  &att_ram_buffer[32]

static char gap_device_name[BT_NAME_LEN_MAX] = "wl80_ble_test";
static u8 complete = 0;
static u8 gap_device_name_len = 0;
static u8 ble_work_state = 0;
static u8 adv_ctrl_en;
static u8 ble_profile_ready;
static OS_MUTEX mutex;
static void (*app_recieve_callback)(void *priv, void *buf, u16 len) = NULL;
static void (*app_ble_state_callback)(void *priv, ble_state_e state) = NULL;
static void (*ble_resume_send_wakeup)(void) = NULL;
static u32 channel_priv;

static int app_send_user_data_check(u16 len);
static int app_send_user_data_do(void *priv, u8 *data, u16 len);
static int app_send_user_data(u16 handle, const u8 *data, u16 len, u8 handle_type);
extern u8 is_in_config_network_state(void);

extern const u8 *bt_get_mac_addr(void);

static const u8 bl_device_config_service_uuid[16] = {
    0x1b, 0x2f, 0x4e, 0x6a, 0x8b, 0x7c, 0x5e, 0x8d,
    0x9d, 0x4a, 0x5d, 0x3d, 0xc0, 0xe5, 0xc1, 0xa8,
};

// Complete Local Name  榛樿鐨勮摑鐗欏悕瀛?extern const char *bt_get_local_name();
extern const char *bt_get_local_name(void);

//閰嶇綉鎴愬洖澶嶅懡浠?static const u8 rsp_cmd0[] = {
static const u8 rsp_cmd0[] = {
    0x4A, 0x4C, 0x00, 0x0e, 0x10, 0x02,
    '{', '"', 's', 't', 'a', 't', 'u', 's', '"', ':', '0', '}',
    0x7C, 0xC3, 0xFF,
};

//姝ｅ湪閰嶇綉鍥炲鍛戒护
static const u8 rsp_cmd1[] = {
    0x4A, 0x4C, 0x00, 0x0e, 0x10, 0x02,
    '{', '"', 's', 't', 'a', 't', 'u', 's', '"', ':', '1', '}',
    0x4F, 0xF2, 0xFF,
};

//閰嶇綉澶辫触鍥炲鍛戒护
static const u8 rsp_cmd2[] = {
    0x4A, 0x4C, 0x00, 0x0e, 0x10, 0x02,
    '{', '"', 's', 't', 'a', 't', 'u', 's', '"', ':', '2', '}',
    0x1A, 0xA1, 0xFF,
};

//鏈壘鍒皊sid鍥炲鍛戒护
static const u8 rsp_cmd3[] = {
    0x4A, 0x4C, 0x00, 0x0e, 0x10, 0x02,
    '{', '"', 's', 't', 'a', 't', 'u', 's', '"', ':', '3', '}',
    0x29, 0x90, 0xFF,
};

//瀵嗙爜閿欒鍥炲鍛戒护
static const u8 rsp_cmd4[] = {
    0x4A, 0x4C, 0x00, 0x0e, 0x10, 0x02,
    '{', '"', 's', 't', 'a', 't', 'u', 's', '"', ':', '4', '}',
    0xB0, 0x07, 0xFF,
};

//------------------------------------------------------
static void send_request_connect_parameter(u8 table_index)
{
    struct conn_update_param_t *param = (void *)&connection_param_table[table_index];//static ram

    log_info("update_request:-%d-%d-%d-%d-\n", param->interval_min, param->interval_max, param->latency, param->timeout);
    if (con_handle) {
        ble_user_cmd_prepare(BLE_CMD_REQ_CONN_PARAM_UPDATE, 2, con_handle, param);
    }
}

static void check_connetion_updata_deal(void)
{
    if (connection_update_enable) {
        if (connection_update_cnt < CONN_PARAM_TABLE_CNT) {
            send_request_connect_parameter(connection_update_cnt);
        }
    }
}

static void connection_update_complete_success(u8 *packet)
{
    int con_handle, conn_interval, conn_latency, conn_timeout;

    con_handle = hci_subevent_le_connection_update_complete_get_connection_handle(packet);
    conn_interval = hci_subevent_le_connection_update_complete_get_conn_interval(packet);
    conn_latency = hci_subevent_le_connection_update_complete_get_conn_latency(packet);
    conn_timeout = hci_subevent_le_connection_update_complete_get_supervision_timeout(packet);

    log_info("conn_interval = %d\n", conn_interval);
    log_info("conn_latency = %d\n", conn_latency);
    log_info("conn_timeout = %d\n", conn_timeout);
}

static void set_ble_work_state(ble_state_e state)
{
    if (state != ble_work_state) {
        log_info("ble_work_st:%x->%x\n", ble_work_state, state);
        ble_work_state = state;
        if (app_ble_state_callback) {
            app_ble_state_callback((void *)channel_priv, state);
        }
    }
}

static ble_state_e get_ble_work_state(void)
{
    return ble_work_state;
}

static void cbk_sm_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    sm_just_event_t *event = (void *)packet;
    u32 tmp32;

    switch (packet_type) {
    case HCI_EVENT_PACKET:
        switch (hci_event_packet_get_type(packet)) {
        case SM_EVENT_JUST_WORKS_REQUEST:
            sm_just_works_confirm(sm_event_just_works_request_get_handle(packet));
            log_info("Just Works Confirmed.\n");
            break;
        case SM_EVENT_PASSKEY_DISPLAY_NUMBER:
            log_info_hexdump(packet, size);
            memcpy(&tmp32, event->data, 4);
            log_info("Passkey display: %06u.\n", tmp32);
            break;
        }
        break;
    }
}

static void can_send_now_wakeup(void)
{
    if (ble_resume_send_wakeup) {
        ble_resume_send_wakeup();
    }
}

static const char *const phy_result[] = {
    "None",
    "1M",
    "2M",
    "Coded",
};

static void server_profile_start(u16 con_handle)
{
    ble_user_cmd_prepare(BLE_CMD_ATT_SEND_INIT, 4, con_handle, att_ram_buffer, ATT_RAM_BUFSIZE, ATT_LOCAL_PAYLOAD_SIZE);
    set_ble_work_state(BLE_ST_CONNECT);
    /* set_connection_data_phy(CONN_SET_CODED_PHY, CONN_SET_CODED_PHY); */
}

/*
 * @section Packet Handler
 *
 * @text The packet handler is used to:
 *        - stop the counter after a disconnect
 *        - send a notification when the requested ATT_EVENT_CAN_SEND_NOW is received
 */

/* LISTING_START(packetHandler): Packet Handler */
static void cbk_packet_handler(uint8_t packet_type, uint16_t channel, uint8_t *packet, uint16_t size)
{
    int mtu;
    u32 tmp;
    u8 status;

    switch (packet_type) {
    case HCI_EVENT_PACKET:
        switch (hci_event_packet_get_type(packet)) {

        /* case DAEMON_EVENT_HCI_PACKET_SENT: */
        /* break; */
        case ATT_EVENT_HANDLE_VALUE_INDICATION_COMPLETE:
            log_info("ATT_EVENT_HANDLE_VALUE_INDICATION_COMPLETE\n");
        case ATT_EVENT_CAN_SEND_NOW:
            can_send_now_wakeup();
            break;

        case HCI_EVENT_LE_META:
            switch (hci_event_le_meta_get_subevent_code(packet)) {
            case HCI_SUBEVENT_LE_ENHANCED_CONNECTION_COMPLETE:
                status = hci_subevent_le_enhanced_connection_complete_get_status(packet);
                if (status) {
                    log_info("LE_SLAVE CONNECTION FAIL!!! %0x\n", status);
                    set_ble_work_state(BLE_ST_DISCONN);
                    break;
                }
                con_handle = hci_subevent_le_enhanced_connection_complete_get_connection_handle(packet);
                log_info("HCI_SUBEVENT_LE_ENHANCED_CONNECTION_COMPLETE : %0x\n", con_handle);
                log_info("conn_interval = %d\n", hci_subevent_le_enhanced_connection_complete_get_conn_interval(packet));
                log_info("conn_latency = %d\n", hci_subevent_le_enhanced_connection_complete_get_conn_latency(packet));
                log_info("conn_timeout = %d\n", hci_subevent_le_enhanced_connection_complete_get_supervision_timeout(packet));
#if defined(CONFIG_BLUE_BLE_TLV_ENABLE) && CONFIG_BLUE_BLE_TLV_ENABLE
                bl_ble_connected = 1;
                bl_notify_ae82_enabled = 0;
                bl_notify_radar_stream_enabled = 0;
                bl_notify_radar_status_enabled = 0;
                log_info("[BL_RADAR] ble connected handle=%x\n", con_handle);
#endif
                server_profile_start(con_handle);
                break;

            case HCI_SUBEVENT_LE_CONNECTION_COMPLETE:
                con_handle = hci_subevent_le_connection_complete_get_connection_handle(packet);
                log_info("HCI_SUBEVENT_LE_CONNECTION_COMPLETE: %0x\n", con_handle);
                connection_update_complete_success(packet + 8);
#if defined(CONFIG_BLUE_BLE_TLV_ENABLE) && CONFIG_BLUE_BLE_TLV_ENABLE
                bl_ble_connected = 1;
                bl_notify_ae82_enabled = 0;
                bl_notify_radar_stream_enabled = 0;
                bl_notify_radar_status_enabled = 0;
                log_info("[BL_RADAR] ble connected handle=%x\n", con_handle);
#endif
                server_profile_start(con_handle);
                break;

            case HCI_SUBEVENT_LE_CONNECTION_UPDATE_COMPLETE:
                connection_update_complete_success(packet);
                break;

            case HCI_SUBEVENT_LE_DATA_LENGTH_CHANGE:
                log_info("APP HCI_SUBEVENT_LE_DATA_LENGTH_CHANGE\n");
                /* set_connection_data_phy(CONN_SET_CODED_PHY, CONN_SET_CODED_PHY); */
                break;

            case HCI_SUBEVENT_LE_PHY_UPDATE_COMPLETE:
                log_info("APP HCI_SUBEVENT_LE_PHY_UPDATE %s\n", hci_event_le_meta_get_phy_update_complete_status(packet) ? "Fail" : "Succ");
                log_info("Tx PHY: %s\n", phy_result[hci_event_le_meta_get_phy_update_complete_tx_phy(packet)]);
                log_info("Rx PHY: %s\n", phy_result[hci_event_le_meta_get_phy_update_complete_rx_phy(packet)]);
                break;
            }
            break;

        case HCI_EVENT_DISCONNECTION_COMPLETE:
            log_info("HCI_EVENT_DISCONNECTION_COMPLETE: %0x\n", packet[5]);
#if defined(CONFIG_BLUE_BLE_TLV_ENABLE) && CONFIG_BLUE_BLE_TLV_ENABLE
            bl_stop_continuous_send();
            bl_ble_connected = 0;
            bl_notify_ae82_enabled = 0;
            bl_notify_radar_stream_enabled = 0;
            bl_notify_radar_status_enabled = 0;
            log_info("[BL_RADAR] ble disconnected\n");
#endif
            con_handle = 0;
            ble_user_cmd_prepare(BLE_CMD_ATT_SEND_INIT, 4, con_handle, 0, 0, 0);
            set_ble_work_state(BLE_ST_DISCONN);
#if !CONFIG_POWER_ON_ENABLE_BLE
            if (is_in_config_network_state()) {
#else
            {
#endif
                os_mutex_pend(&mutex, 0);
                bt_ble_adv_enable(1);
                complete = 0;
                os_mutex_post(&mutex);
            }
            connection_update_cnt = 0;
            break;

        case ATT_EVENT_MTU_EXCHANGE_COMPLETE:
            mtu = att_event_mtu_exchange_complete_get_MTU(packet) - 3;
            log_info("ATT MTU = %u\n", mtu);
            ble_user_cmd_prepare(BLE_CMD_ATT_MTU_SIZE, 1, mtu);
            break;

        case HCI_EVENT_VENDOR_REMOTE_TEST:
            log_info("--- HCI_EVENT_VENDOR_REMOTE_TEST\n");
            break;

        case L2CAP_EVENT_CONNECTION_PARAMETER_UPDATE_RESPONSE:
            tmp = little_endian_read_16(packet, 4);
            log_info("-update_rsp: %02x\n", tmp);
            if (tmp) {
                connection_update_cnt++;
                log_info("remoter reject!!!\n");
                check_connetion_updata_deal();
            } else {
                connection_update_cnt = CONN_PARAM_TABLE_CNT;
            }
            break;

        case HCI_EVENT_ENCRYPTION_CHANGE:
            log_info("HCI_EVENT_ENCRYPTION_CHANGE= %d\n", packet[2]);
            break;
        }
        break;
    }
}

#if defined(CONFIG_BLUE_BLE_TLV_ENABLE) && CONFIG_BLUE_BLE_TLV_ENABLE
static u16 bl_att_copy_read_value(const u8 *value, u16 value_len, u16 offset, u8 *buffer, u16 buffer_size)
{
    u16 copy_len;

    if (offset >= value_len) {
        return 0;
    }

    if (!buffer) {
        return value_len;
    }

    copy_len = value_len - offset;
    if (copy_len > buffer_size) {
        copy_len = buffer_size;
    }

    memcpy(buffer, value + offset, copy_len);
    return copy_len;
}

static void bl_mac_to_string(char *out, u16 out_len)
{
    const u8 *mac = bt_get_mac_addr();

    if (!out || out_len < 18 || !mac) {
        return;
    }

    sprintf(out, "%02X:%02X:%02X:%02X:%02X:%02X",
            mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static int bl_append_device_sn(struct bl_tlv_builder *builder)
{
    const u8 *mac = bt_get_mac_addr();
    u8 sn[8] = {0xAC, 0x79, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

    if (mac) {
        memcpy(&sn[2], mac, 6);
    }

    return bl_tlv_append_tlv_block(builder, BL_TLV_DEVICE_SN, sn, sizeof(sn));
}

static void bl_append_device_identity(struct bl_tlv_builder *builder)
{
    char mac_str[18] = {0};

    bl_append_device_sn(builder);
    bl_tlv_append_tlv_string(builder, BL_TLV_PROTOCOL_VERSION, "1.0.0");
    bl_tlv_append_tlv_string(builder, BL_TLV_FIRMWARE_VERSION, "JL_AUDIO_BL");
    bl_tlv_append_tlv_string(builder, BL_TLV_DEVICE_TYPE, "Radar");
    bl_mac_to_string(mac_str, sizeof(mac_str));
    bl_tlv_append_tlv_string(builder, BL_TLV_MAC_ADDRESS, mac_str);
}

static u16 bl_build_device_info_read_frame(u8 *out, u16 out_len)
{
    u8 payload[128];
    struct bl_tlv_builder builder;
    int frame_len;

    bl_tlv_builder_init(&builder, payload, sizeof(payload));
    bl_tlv_append_tlv_u8(&builder, BL_TLV_RESULT_CODE, BL_RESULT_SUCCESS);
    bl_append_device_identity(&builder);
    bl_tlv_append_tlv_u8(&builder, BL_TLV_WIFI_CONFIGURED, 0);
    bl_tlv_append_tlv_u8(&builder, BL_TLV_WIFI_CONNECTED, 0);
    bl_tlv_append_tlv_u8(&builder, BL_TLV_WIFI_STATUS, BL_DEV_WIFI_DISCONNECTED);

    frame_len = bl_tlv_encode_frame(BL_CMD_QUERY_STATUS, 0, payload, builder.len, out, out_len);
    if (frame_len < 0) {
        return 0;
    }

    return (u16)frame_len;
}
#endif

/* LISTING_END */

/*
 * @section ATT Read
 *
 * @text The ATT Server handles all reads to constant data. For dynamic data like the custom characteristic, the registered
 * att_read_callback is called. To handle long characteristics and long reads, the att_read_callback is first called
 * with buffer == NULL, to request the total value length. Then it will be called again requesting a chunk of the value.
 * See Listing attRead.
 */

/* LISTING_START(attRead): ATT Read */

// ATT Client Read Callback for Dynamic Data
// - if buffer == NULL, don't copy data, just return size of value
// - if buffer != NULL, copy data and return number bytes copied
// @param offset defines start of attribute value
static uint16_t att_read_callback(hci_con_handle_t connection_handle, uint16_t att_handle, uint16_t offset, uint8_t *buffer, uint16_t buffer_size)
{
    uint16_t  att_value_len = 0;
    uint16_t handle = att_handle;

    log_info("read_callback, handle= 0x%04x,buffer= %08x\n", handle, (u32)buffer);

    switch (handle) {
    case ATT_CHARACTERISTIC_2a00_01_VALUE_HANDLE:
        att_value_len = gap_device_name_len;

        if ((offset >= att_value_len) || (offset + buffer_size) > att_value_len) {
            break;
        }

        if (buffer) {
            memcpy(buffer, &gap_device_name[offset], buffer_size);
            att_value_len = buffer_size;
            log_info("\n------read gap_name: %s \n", gap_device_name);
        }
        break;

    case ATT_CHARACTERISTIC_ae82_01_CLIENT_CONFIGURATION_HANDLE:
    case ATT_CHARACTERISTIC_DEVICE_INFO_CLIENT_CONFIGURATION_HANDLE:
    case ATT_CHARACTERISTIC_RADAR_STREAM_CLIENT_CONFIGURATION_HANDLE:
    case ATT_CHARACTERISTIC_RADAR_STATUS_CLIENT_CONFIGURATION_HANDLE:
        if (buffer) {
            buffer[0] = att_get_ccc_config(handle);
            buffer[1] = 0;
        }
        att_value_len = 2;
        break;

    case ATT_CHARACTERISTIC_DEVICE_INFO_VALUE_HANDLE: {
#if defined(CONFIG_BLUE_BLE_TLV_ENABLE) && CONFIG_BLUE_BLE_TLV_ENABLE
        u8 device_info[160];
        u16 device_info_len;

        device_info_len = bl_build_device_info_read_frame(device_info, sizeof(device_info));
        if (buffer && !offset) {
            log_info("device_info_read(%d):", device_info_len);
            log_info_hexdump(device_info, device_info_len);
        }
        att_value_len = bl_att_copy_read_value(device_info, device_info_len, offset, buffer, buffer_size);
#else
        const char device_info[] = "JL_AUDIO_BL";

        att_value_len = sizeof(device_info) - 1;
        if ((offset >= att_value_len) || (offset + buffer_size) > att_value_len) {
            break;
        }
        if (buffer) {
            memcpy(buffer, &device_info[offset], buffer_size);
            att_value_len = buffer_size;
        }
#endif
        break;
    }

    default:
        break;
    }

    log_info("att_value_len= %d\n", att_value_len);
    return att_value_len;
}

static u16 user_buf_offset = 0, user_data_size = 0;
static u8 user_buf[128];
static void check_net_info_if_recv_complete(void)
{
    if (user_buf[user_buf_offset - 1] == 0xFF && user_buf_offset == user_data_size + 7) {
        user_buf[sizeof(user_buf) - 1] = 0;
        extern int bt_net_config_set_ssid_pwd(const char *data);
        extern u16 CRC16(const void *ptr, u32 len);
        u16 crc16 = user_buf[user_buf_offset - 2] + (user_buf[user_buf_offset - 3] << 8);
        put_buf(&user_buf[2], user_data_size + 2);
        if (crc16 == CRC16(&user_buf[2], user_data_size + 2)) {
            //鍘绘帀2byte crc 1byte 缁撴潫绗?            user_buf[user_buf_offset - 3] = 0;
            if (0 == bt_net_config_set_ssid_pwd((const char *)&user_buf[6])) {
                app_send_user_data(ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE, rsp_cmd1, sizeof(rsp_cmd1), ATT_OP_AUTO_READ_CCC);
                complete = 1;
                user_buf_offset = 0;
                user_data_size = 0;
                memset(user_buf, 0, sizeof(user_buf));
            }
        } else {
            app_send_user_data(ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE, rsp_cmd2, sizeof(rsp_cmd2), ATT_OP_AUTO_READ_CCC);
            user_buf_offset = 0;
            user_data_size = 0;
            memset(user_buf, 0, sizeof(user_buf));
        }
    }
}

#if defined(CONFIG_BLUE_BLE_TLV_ENABLE) && CONFIG_BLUE_BLE_TLV_ENABLE

#define BL_BLE_NOTIFY_CHUNK_SIZE 20
#define BL_WIFI_SCAN_DELAY_MS    2200
#define BL_WIFI_CONFIG_POLL_MS   500
#define BL_WIFI_CONFIG_TIMEOUT_MS 60000
#define BL_WIFI_CONFIG_NO_RESULT 0xff
#define BL_DEFAULT_CONTINUOUS_INTERVAL_MS 1000
#define BL_COMPAT_QUERY_RADAR_PUSH_ENABLE 1
#define BL_COMPAT_RADAR_STATUS_PUSH_ENABLE 1
#define BL_IGNORE_STOP_CONTINUOUS_ENABLE 1

static struct bl_tlv_parser bl_parser;
static u8 bl_wifi_config_active;
static u8 bl_wifi_config_seq;
static u8 bl_wifi_connected;
static u8 bl_wifi_config_pending_result = BL_WIFI_CONFIG_NO_RESULT;
static u16 bl_wifi_config_timer;
static u16 bl_wifi_connect_start_timer;
static u16 bl_wifi_persist_timer;
static u32 bl_wifi_config_start_ms;
static u8 bl_wifi_attempt_transition_seen;
static char bl_wifi_ssid[33];
static char bl_wifi_pwd[65];
static u8 bl_wifi_ssid_len;
static u8 bl_wifi_pwd_len;

static u8 bl_wifi_scan_active;
static u8 bl_wifi_scan_seq;
static u16 bl_wifi_scan_timer;

static u8 bl_continuous_enabled;
static u8 bl_continuous_seq;
static u16 bl_continuous_timer;
static u16 bl_continuous_interval_ms;
static u32 bl_radar_last_log_ms;
static u32 bl_radar_last_tx_ms;
static u8 bl_bt_music_enabled;

enum bl_wifi_config_state {
    BL_WIFI_STATE_IDLE,
    BL_WIFI_STATE_CONFIG_RECEIVED,
    BL_WIFI_STATE_STA_STARTING,
    BL_WIFI_STATE_SCANNING,
    BL_WIFI_STATE_ASSOCIATING,
    BL_WIFI_STATE_CONNECTED,
    BL_WIFI_STATE_DHCP_OK,
    BL_WIFI_STATE_PERSISTED,
    BL_WIFI_STATE_FAILED,
};

static u8 bl_wifi_config_state;
static u16 bl_wifi_clear_timer;
static u8 bl_wifi_clear_seq;

extern void wifi_sta_connect(char *ssid, char *pwd, char save);
extern void wifi_sta_connect_len(char *ssid, u8 ssid_len, char *pwd, u8 pwd_len, char save);
extern int get_wifi_scan_ssid_info(struct wifi_scan_ssid_info **ssid_info);
extern int wifi_scan_req(void);
extern u32 timer_get_ms(void);
#ifdef CONFIG_BT_ENABLE
extern int bt_music_set_enable(u8 enable);
#endif

static u8 bl_is_notify_enabled_for_handle(u16 handle)
{
    switch (handle) {
    case ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE:
        return bl_notify_ae82_enabled;
    case ATT_CHARACTERISTIC_RADAR_STREAM_VALUE_HANDLE:
        return bl_notify_radar_stream_enabled;
    case ATT_CHARACTERISTIC_RADAR_STATUS_VALUE_HANDLE:
        return bl_notify_radar_status_enabled;
    default:
        return 0;
    }
}

static int bl_ble_send_raw(u16 handle, const u8 *data, u16 len)
{
    u16 offset = 0;
    u16 chunk;
    int ret;

    if (!bl_ble_connected || !con_handle) {
        log_info("[BL_RADAR] tx skip reason=not connected\n");
        return APP_BLE_OPERATION_ERROR;
    }
    if (!bl_is_notify_enabled_for_handle(handle)) {
        log_info("[BL_RADAR] tx skip reason=notify disabled handle=0x%04x\n", handle);
        return APP_BLE_NO_WRITE_CCC;
    }

    while (offset < len) {
        chunk = len - offset;
        if (chunk > BL_BLE_NOTIFY_CHUNK_SIZE) {
            chunk = BL_BLE_NOTIFY_CHUNK_SIZE;
        }

        ret = app_send_user_data(handle, data + offset,
                                 chunk,
                                 ATT_OP_AUTO_READ_CCC);
        if (ret) {
            return ret;
        }
        offset += chunk;
    }

    return 0;
}

static int bl_ble_send_frame_to_handle(u16 handle, u8 cmd, u8 seq, const u8 *payload, u16 payload_len)
{
    u8 frame[BL_TLV_MAX_PAYLOAD + 9];
    int frame_len;

    if (payload_len > BL_TLV_MAX_PAYLOAD) {
        log_info("[BL_RADAR] tx skip reason=invalid len cmd=0x%02x len=%u\n", cmd, payload_len);
        return -1;
    }

    frame_len = bl_tlv_encode_frame(cmd, seq, payload, payload_len, frame, sizeof(frame));
    if (frame_len < 0) {
        log_info("[BL_RADAR] tx skip reason=encode fail cmd=0x%02x len=%u\n", cmd, payload_len);
        return -1;
    }

    log_info("bl_tx cmd=0x%02x,seq=%d,len=%d,handle=0x%04x\n", cmd, seq, frame_len, handle);
    if (frame_len <= 96) {
        log_info_hexdump(frame, frame_len);
    }

    frame_len = bl_ble_send_raw(handle, frame, (u16)frame_len);
    if (!frame_len) {
        bl_radar_last_tx_ms = timer_get_ms();
    } else {
        log_info("[BL_RADAR] tx fail cmd=0x%02x ret=%d\n", cmd, frame_len);
    }
    return frame_len;
}

static int bl_ble_send_frame(u8 cmd, u8 seq, const u8 *payload, u16 payload_len)
{
    return bl_ble_send_frame_to_handle(ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE,
                                       cmd, seq, payload, payload_len);
}

static int bl_ble_send_result(u8 cmd, u8 seq, u8 result)
{
    u8 payload[8];
    struct bl_tlv_builder builder;

    bl_tlv_builder_init(&builder, payload, sizeof(payload));
    bl_tlv_append_tlv_u8(&builder, BL_TLV_RESULT_CODE, result);
    return bl_ble_send_frame(cmd, seq, payload, builder.len);
}

static int bl_ble_send_error(u8 cmd, u8 seq, u8 result)
{
    return bl_ble_send_result(cmd, seq, result);
}

static int bl_copy_tlv_string(char *dst, u16 dst_size, const u8 *src, u16 src_len)
{
    if (!dst || !dst_size || !src || src_len >= dst_size) {
        return -1;
    }

    memcpy(dst, src, src_len);
    dst[src_len] = 0;
    return 0;
}

static u8 bl_wifi_security_map(WIFI_802_11_AUTH_MODE mode)
{
    switch (mode) {
    case WIFI_AUTH_MODE_OPEN:
        return 0;
    case WIFI_AUTH_MODE_WEP:
        return 1;
    case WIFI_AUTH_MODE_WPA:
    case WIFI_AUTH_MODE_WPAWPA2PSK:
        return 2;
    case WIFI_AUTH_MODE_WPA2PSK:
        return 3;
    case WIFI_AUTH_MODE_WPA3SAE:
    case WIFI_AUTH_MODE_WPA2PSKWPA3SAE:
    case WIFI_AUTH_MODE_WPA3H2E:
        return 4;
    default:
        return 255;
    }
}

static int bl_get_sta_ip_string(char *ip, u16 ip_len)
{
    struct netif_info netif_info;

    if (!ip || ip_len < 16) {
        return -1;
    }

    memset(&netif_info, 0, sizeof(netif_info));
    lwip_get_netif_info(1, &netif_info);
    inet_ntoa_r(netif_info.ip, ip, ip_len);
    if (!strcmp(ip, "0.0.0.0")) {
        ip[0] = 0;
        return -1;
    }
    return 0;
}

static u8 bl_is_wifi_connected(void)
{
    return wifi_get_sta_connect_state() == WIFI_STA_NETWORK_STACK_DHCP_SUCC;
}

static int bl_get_current_wifi_ssid(char *ssid, u16 ssid_len)
{
    struct wifi_mode_info info = {0};
    const char *src = NULL;
    u16 len;

    if (!ssid || ssid_len < 2 || !bl_is_wifi_connected()) {
        return -1;
    }

    ssid[0] = 0;
    info.mode = STA_MODE;
    wifi_get_mode_cur_info(&info);
    if (info.ssid && info.ssid[0]) {
        src = info.ssid;
    } else if (bl_wifi_ssid_len && bl_wifi_ssid[0]) {
        src = bl_wifi_ssid;
    }

    if (!src) {
        return -1;
    }

    len = strlen(src);
    if (len >= ssid_len) {
        len = ssid_len - 1;
    }
    memcpy(ssid, src, len);
    ssid[len] = 0;

    return len ? 0 : -1;
}

static u8 bl_current_wifi_matches_target(void)
{
    char ssid[sizeof(bl_wifi_ssid)] = {0};
    u16 len;

    if (bl_get_current_wifi_ssid(ssid, sizeof(ssid))) {
        return 0;
    }
    len = strlen(ssid);
    return len == bl_wifi_ssid_len && !memcmp(ssid, bl_wifi_ssid, len);
}

static int bl_send_wifi_config_final(u8 result, u8 connected)
{
    u8 payload[96];
    char ip[16] = {0};
    struct bl_tlv_builder builder;
    int ret;

    if (!bl_wifi_config_active) {
        return 0;
    }

    bl_wifi_connected = connected;
    bl_wifi_config_pending_result = result;
    bl_tlv_builder_init(&builder, payload, sizeof(payload));
    bl_tlv_append_tlv_u8(&builder, BL_TLV_RESULT_CODE, result);
    bl_tlv_append_tlv_block(&builder, BL_TLV_SSID, bl_wifi_ssid, bl_wifi_ssid_len);
    bl_tlv_append_tlv_u8(&builder, BL_TLV_WIFI_CONNECTED, bl_wifi_connected);
    bl_tlv_append_tlv_u8(&builder, BL_TLV_WIFI_STATUS,
                         bl_wifi_connected ? BL_DEV_WIFI_CONNECTED : BL_DEV_WIFI_FAILED);
    if (bl_wifi_connected && !bl_get_sta_ip_string(ip, sizeof(ip))) {
        bl_tlv_append_tlv_string(&builder, BL_TLV_IP_ADDRESS, ip);
    }

    ret = bl_ble_send_frame(BL_CMD_WIFI_CONFIG, bl_wifi_config_seq, payload, builder.len);
    if (ret) {
        log_info("[BL_WIFI] final notify retry result=0x%02x ret=%d\n", result, ret);
        return 1;
    }

    log_info("[BL_WIFI] config finished result=0x%02x connected=%u ip=%s\n",
             result, bl_wifi_connected, ip);
    bl_wifi_config_active = 0;
    bl_wifi_config_pending_result = BL_WIFI_CONFIG_NO_RESULT;
    memset(bl_wifi_pwd, 0, sizeof(bl_wifi_pwd));
    bl_wifi_pwd_len = 0;
    if (result != BL_RESULT_SUCCESS) {
        memset(bl_wifi_ssid, 0, sizeof(bl_wifi_ssid));
        bl_wifi_ssid_len = 0;
    }
    if (bl_wifi_config_timer) {
        sys_timeout_del(bl_wifi_config_timer);
        bl_wifi_config_timer = 0;
    }
    if (bl_wifi_connect_start_timer) {
        sys_timeout_del(bl_wifi_connect_start_timer);
        bl_wifi_connect_start_timer = 0;
    }
    if (bl_wifi_persist_timer) {
        sys_timeout_del(bl_wifi_persist_timer);
        bl_wifi_persist_timer = 0;
    }
    return 1;
}

static void bl_wifi_persist_cb(void *priv)
{
    int ret;

    (void)priv;
    bl_wifi_persist_timer = 0;
    if (!bl_wifi_config_active || bl_wifi_config_state != BL_WIFI_STATE_DHCP_OK) {
        return;
    }

    ret = wifi_credentials_save(bl_wifi_ssid, bl_wifi_ssid_len,
                                bl_wifi_pwd, bl_wifi_pwd_len);
    if (ret) {
        bl_wifi_config_state = BL_WIFI_STATE_FAILED;
        puts("[BL_WIFI] persist failed\n");
        bl_send_wifi_config_final(BL_ERR_DEV_STORAGE_FAIL, 1);
        return;
    }

    bl_wifi_config_state = BL_WIFI_STATE_PERSISTED;
    puts("[BL_WIFI] state=PERSISTED\n");
    bl_send_wifi_config_final(BL_RESULT_SUCCESS, 1);
}

static void bl_schedule_wifi_persist(void)
{
    if (!bl_wifi_config_active ||
        bl_wifi_config_state < BL_WIFI_STATE_STA_STARTING ||
        bl_wifi_config_state >= BL_WIFI_STATE_DHCP_OK ||
        !bl_wifi_attempt_transition_seen ||
        !bl_current_wifi_matches_target()) {
        return;
    }

    bl_wifi_config_state = BL_WIFI_STATE_DHCP_OK;
    puts("[WIFI_EVENT] dhcp success\n");
    bl_wifi_persist_timer = sys_timeout_add_to_task("app_core", NULL,
                                                    bl_wifi_persist_cb, 1);
    if (!bl_wifi_persist_timer) {
        bl_wifi_config_state = BL_WIFI_STATE_FAILED;
        puts("[BL_WIFI] persist task schedule failed\n");
        bl_send_wifi_config_final(BL_ERR_DEV_QUEUE_FULL, 1);
    }
}

static void bl_wifi_connect_start_cb(void *priv)
{
    (void)priv;
    bl_wifi_connect_start_timer = 0;
    if (!bl_wifi_config_active || bl_wifi_config_state != BL_WIFI_STATE_CONFIG_RECEIVED) {
        return;
    }

    bl_wifi_config_state = BL_WIFI_STATE_STA_STARTING;
    wifi_set_smp_cfg_just_monitor_mode(0);
    puts("[WIFI_EVENT] sta starting\n");
    printf("[WIFI_CONNECT] start ssid_len=%u pwd_len=%u security=%s\n",
           bl_wifi_ssid_len, bl_wifi_pwd_len,
           bl_wifi_pwd_len ? "WPA2-PSK" : "OPEN");
    /* save=0 is intentional: credentials are committed only after DHCP. */
    bl_wifi_config_state = BL_WIFI_STATE_SCANNING;
    wifi_sta_connect_len(bl_wifi_ssid, bl_wifi_ssid_len,
                         bl_wifi_pwd, bl_wifi_pwd_len, 0);
    if (bl_wifi_config_state == BL_WIFI_STATE_SCANNING) {
        bl_wifi_config_state = BL_WIFI_STATE_ASSOCIATING;
    }
    if (wifi_get_sta_connect_state() != WIFI_STA_NETWORK_STACK_DHCP_SUCC) {
        bl_wifi_attempt_transition_seen = 1;
    }
}

static int bl_schedule_wifi_connect(void)
{
    bl_wifi_connect_start_timer = sys_timeout_add_to_task("app_core", NULL,
                                                          bl_wifi_connect_start_cb, 10);
    if (!bl_wifi_connect_start_timer) {
        bl_wifi_config_state = BL_WIFI_STATE_FAILED;
        bl_send_wifi_config_final(BL_ERR_DEV_QUEUE_FULL, 0);
        return -1;
    }
    return 0;
}

static void bl_wifi_config_poll_cb(void *priv)
{
    u32 elapsed;
    enum wifi_sta_connect_state sta_state;

    bl_wifi_config_timer = 0;
    if (!bl_wifi_config_active) {
        return;
    }

    sta_state = wifi_get_sta_connect_state();
    if (bl_wifi_config_state >= BL_WIFI_STATE_STA_STARTING &&
        sta_state != WIFI_STA_NETWORK_STACK_DHCP_SUCC) {
        bl_wifi_attempt_transition_seen = 1;
    }
    if (bl_wifi_config_pending_result != BL_WIFI_CONFIG_NO_RESULT) {
        bl_send_wifi_config_final(bl_wifi_config_pending_result, bl_wifi_connected);
    } else if (sta_state == WIFI_STA_NETWORK_STACK_DHCP_SUCC) {
        /* DHCP is the real provisioning completion point. Persistence and
         * the final BLE response are completed from the application task. */
        if (bl_wifi_attempt_transition_seen && bl_current_wifi_matches_target()) {
            bl_schedule_wifi_persist();
        }
    } else if (sta_state == WIFI_STA_CONNECT_SUCC) {
        if (bl_wifi_config_state < BL_WIFI_STATE_CONNECTED) {
            bl_wifi_config_state = BL_WIFI_STATE_CONNECTED;
            puts("[WIFI_EVENT] associated\n");
        }
    } else if (sta_state == WIFI_STA_CONNECT_TIMEOUT_NOT_FOUND_SSID) {
        bl_wifi_config_state = BL_WIFI_STATE_FAILED;
        bl_send_wifi_config_final(BL_ERR_WIFI_SSID_NOT_FOUND, 0);
    } else if (sta_state == WIFI_STA_CONNECT_ASSOCIAT_FAIL) {
        bl_wifi_config_state = BL_WIFI_STATE_FAILED;
        bl_send_wifi_config_final(BL_ERR_WIFI_WRONG_PASSWORD, 0);
    } else if (sta_state == WIFI_STA_CONNECT_ASSOCIAT_TIMEOUT ||
               sta_state == WIFI_STA_NETWORK_STACK_DHCP_TIMEOUT) {
        bl_wifi_config_state = BL_WIFI_STATE_FAILED;
        bl_send_wifi_config_final(BL_ERR_WIFI_CONNECT_TIMEOUT, 0);
    } else {
        elapsed = timer_get_ms() - bl_wifi_config_start_ms;
        if (elapsed >= BL_WIFI_CONFIG_TIMEOUT_MS) {
            log_info("[BL_WIFI] config timeout elapsed=%u ms\n", elapsed);
            bl_wifi_config_state = BL_WIFI_STATE_FAILED;
            bl_send_wifi_config_final(BL_ERR_WIFI_CONNECT_TIMEOUT, 0);
        }
    }

    if (bl_wifi_config_active && !bl_wifi_config_timer) {
        bl_wifi_config_timer = sys_timeout_add(NULL, bl_wifi_config_poll_cb,
                                               BL_WIFI_CONFIG_POLL_MS);
    }
}

static void bl_start_wifi_config_poll(void)
{
    if (bl_wifi_config_timer) {
        sys_timeout_del(bl_wifi_config_timer);
        bl_wifi_config_timer = 0;
    }
    bl_wifi_config_start_ms = timer_get_ms();
    bl_wifi_config_pending_result = BL_WIFI_CONFIG_NO_RESULT;
    bl_wifi_config_timer = sys_timeout_add(NULL, bl_wifi_config_poll_cb,
                                           BL_WIFI_CONFIG_POLL_MS);
    if (!bl_wifi_config_timer) {
        log_info("[BL_WIFI] failed to start config watchdog\n");
    }
}

static int bl_build_radar_payload(struct bl_tlv_builder *builder)
{
    struct radar_r60abd1_data data;
    u32 now = timer_get_ms();

    if (radar_r60abd1_get_data(&data)) {
        memset(&data, 0, sizeof(data));
    }

    bl_tlv_append_tlv_u8(builder, BL_TLV_RESULT_CODE, BL_RESULT_SUCCESS);
    bl_tlv_append_tlv_u32(builder, BL_TLV_TIMESTAMP, now);
    bl_tlv_append_tlv_u8(builder, BL_TLV_PRESENCE, data.presence);
    bl_tlv_append_tlv_u16(builder, BL_TLV_HEART_RATE_X10, data.heart_rate_x10);
    bl_tlv_append_tlv_u16(builder, BL_TLV_BREATH_RATE_X10, data.breath_rate_x10);
    bl_tlv_append_tlv_u8(builder, BL_TLV_MOTION, data.motion);
    bl_tlv_append_tlv_u8(builder, BL_TLV_SLEEP_STATE, data.sleep_state);
    bl_tlv_append_tlv_u16(builder, BL_TLV_DISTANCE_CM, data.distance_cm);
    bl_tlv_append_tlv_i16(builder, BL_TLV_POS_X_MM, data.pos_x_mm);
    bl_tlv_append_tlv_i16(builder, BL_TLV_POS_Y_MM, data.pos_y_mm);
    bl_tlv_append_tlv_i16(builder, BL_TLV_POS_Z_MM, data.pos_z_mm);
    bl_tlv_append_tlv_u8(builder, BL_TLV_BODY_MOVEMENT, data.body_movement);
    bl_tlv_append_tlv_u8(builder, BL_TLV_HEART_WAVEFORM, data.heart_waveform);
    bl_tlv_append_tlv_u8(builder, BL_TLV_BREATH_WAVEFORM, data.breath_waveform);

    if (now - bl_radar_last_log_ms >= 5000) {
        u32 age = data.update_ms ? now - data.update_ms : 0xffffffff;

        bl_radar_last_log_ms = now;
        log_info("[BL_RADAR] push age=%u rx=%u frame=%u crc_err=%u presence=%u motion=%u dist=%u hr=%u br=%u wave=%u/%u\n",
                 age, data.rx_bytes, data.frame_count, data.checksum_errors,
                 data.presence, data.motion, data.distance_cm,
                 data.heart_rate_x10, data.breath_rate_x10,
                 data.heart_waveform, data.breath_waveform);
    }

    return 0;
}

static int bl_send_radar_frame(u8 cmd, u8 seq)
{
    u8 payload[160];
    struct bl_tlv_builder builder;
    u16 handle = ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE;

    bl_tlv_builder_init(&builder, payload, sizeof(payload));
    bl_build_radar_payload(&builder);

    if (cmd == BL_CMD_CONTINUOUS_PUSH) {
        handle = ATT_CHARACTERISTIC_RADAR_STREAM_VALUE_HANDLE;
    } else if (cmd == BL_CMD_RADAR_STATUS_PUSH) {
        handle = ATT_CHARACTERISTIC_RADAR_STATUS_VALUE_HANDLE;
    }

    return bl_ble_send_frame_to_handle(handle, cmd, seq, payload, builder.len);
}

static void bl_continuous_timer_cb(void *priv)
{
    if (!bl_continuous_enabled) {
        return;
    }

#if BL_COMPAT_QUERY_RADAR_PUSH_ENABLE
    bl_send_radar_frame(BL_CMD_QUERY_RADAR, bl_continuous_seq);
#endif
#if BL_COMPAT_RADAR_STATUS_PUSH_ENABLE
    bl_send_radar_frame(BL_CMD_RADAR_STATUS_PUSH, bl_continuous_seq);
#endif
    bl_send_radar_frame(BL_CMD_CONTINUOUS_PUSH, bl_continuous_seq++);
}

static void bl_stop_continuous_send(void)
{
    bl_continuous_enabled = 0;
    if (bl_continuous_timer) {
        sys_timer_del(bl_continuous_timer);
        bl_continuous_timer = 0;
    }
}

static void bl_start_continuous_send(u16 interval_ms)
{
    if (interval_ms < 100 || interval_ms > 10000) {
        interval_ms = BL_DEFAULT_CONTINUOUS_INTERVAL_MS;
    }

    bl_stop_continuous_send();
    bl_continuous_enabled = 1;
    bl_continuous_seq = 0;
    bl_continuous_interval_ms = interval_ms;
    bl_continuous_timer = sys_timer_add(NULL, bl_continuous_timer_cb, bl_continuous_interval_ms);
    log_info("[BL_RADAR] continuous start interval=%u\n", bl_continuous_interval_ms);
}

static int bl_process_ping(const struct bl_tlv_frame *frame)
{
    u8 payload[BL_TLV_MAX_PAYLOAD];
    struct bl_tlv_builder builder;

    bl_tlv_builder_init(&builder, payload, sizeof(payload));
    bl_tlv_append_tlv_u8(&builder, BL_TLV_RESULT_CODE, BL_RESULT_SUCCESS);
    if (frame->data_len) {
        bl_tlv_append_tlv_block(&builder, BL_TLV_ECHO_CONTENT, frame->data, frame->data_len);
    }
    return bl_ble_send_frame(BL_CMD_PING, frame->seq, payload, builder.len);
}

static int bl_process_query_status(const struct bl_tlv_frame *frame)
{
    u8 payload[BL_TLV_MAX_PAYLOAD];
    char ip[16] = {0};
    char ssid[33] = {0};
    struct bl_tlv_builder builder;
    u8 wifi_connected = bl_is_wifi_connected();

    bl_tlv_builder_init(&builder, payload, sizeof(payload));
    bl_tlv_append_tlv_u8(&builder, BL_TLV_RESULT_CODE, BL_RESULT_SUCCESS);
    bl_append_device_identity(&builder);
    bl_tlv_append_tlv_u8(&builder, BL_TLV_WIFI_CONFIGURED,
                         (wifi_connected || bl_wifi_ssid_len) ? 1 : 0);
    bl_tlv_append_tlv_u8(&builder, BL_TLV_WIFI_CONNECTED, wifi_connected);
    bl_tlv_append_tlv_u8(&builder, BL_TLV_WIFI_STATUS,
                         wifi_connected ? BL_DEV_WIFI_CONNECTED :
                         (bl_wifi_config_active ? BL_DEV_WIFI_CONNECTING : BL_DEV_WIFI_DISCONNECTED));
    bl_tlv_append_tlv_u8(&builder, BL_TLV_BT_MUSIC_ENABLED, bl_bt_music_enabled);
    if (wifi_connected) {
        if (!bl_get_sta_ip_string(ip, sizeof(ip))) {
            bl_tlv_append_tlv_string(&builder, BL_TLV_IP_ADDRESS, ip);
        }
        if (!bl_get_current_wifi_ssid(ssid, sizeof(ssid))) {
            bl_tlv_append_tlv_string(&builder, BL_TLV_SSID, ssid);
        }
    }

    return bl_ble_send_frame(BL_CMD_QUERY_STATUS, frame->seq, payload, builder.len);
}

static int bl_process_query_radar(const struct bl_tlv_frame *frame)
{
    int ret = bl_send_radar_frame(BL_CMD_QUERY_RADAR, frame->seq);

    log_info("[BL_RADAR] query once seq=%u continuous=%u ae82=%u stream=%u status=%u\n",
             frame->seq, bl_continuous_enabled,
             bl_notify_ae82_enabled, bl_notify_radar_stream_enabled,
             bl_notify_radar_status_enabled);
    if (!bl_continuous_enabled) {
        bl_start_continuous_send(BL_DEFAULT_CONTINUOUS_INTERVAL_MS);
    }
    return ret;
}

static int bl_process_start_continuous(const struct bl_tlv_frame *frame)
{
    u16 offset = 0;
    u8 type;
    u16 len;
    const u8 *value;
    u16 interval = 0;
    u8 payload[16];
    struct bl_tlv_builder builder;

    while (bl_tlv_read_next(frame->data, frame->data_len, &offset, &type, &len, &value)) {
        if (type == BL_TLV_INTERVAL_MS && len == 2) {
            interval = bl_tlv_read_be16(value);
        }
    }

    if (interval < 100 || interval > 10000) {
        return bl_ble_send_error(BL_CMD_START_CONTINUOUS, frame->seq,
                                 interval ? BL_ERR_PROTO_PARAM_INVALID : BL_ERR_PROTO_PARAM_MISSING);
    }

    log_info("[BL_RADAR] cmd=0x14 start request interval=%u continuous_before=%u\n",
             interval, bl_continuous_enabled);
    bl_start_continuous_send(interval);

    bl_tlv_builder_init(&builder, payload, sizeof(payload));
    bl_tlv_append_tlv_u8(&builder, BL_TLV_RESULT_CODE, BL_RESULT_SUCCESS);
    bl_tlv_append_tlv_u16(&builder, BL_TLV_INTERVAL_MS, bl_continuous_interval_ms);
    return bl_ble_send_frame(BL_CMD_START_CONTINUOUS, frame->seq, payload, builder.len);
}

static int bl_process_stop_continuous(const struct bl_tlv_frame *frame)
{
    u8 continuous_before = bl_continuous_enabled;

#if BL_IGNORE_STOP_CONTINUOUS_ENABLE
    log_info("[BL_RADAR] cmd=0x16 received, action=ignore, continuous_before=%u, continuous_after=%u\n",
             continuous_before, bl_continuous_enabled);
#else
    bl_stop_continuous_send();
    log_info("[BL_RADAR] cmd=0x16 received, action=stop, continuous_before=%u, continuous_after=%u\n",
             continuous_before, bl_continuous_enabled);
#endif
    return bl_ble_send_result(BL_CMD_STOP_CONTINUOUS, frame->seq, BL_RESULT_SUCCESS);
}

static int bl_process_wifi_config(const struct bl_tlv_frame *frame)
{
    u16 offset = 0;
    u8 type;
    u16 len;
    const u8 *value;
    char ssid[sizeof(bl_wifi_ssid)] = {0};
    char pwd[sizeof(bl_wifi_pwd)] = {0};
    u8 ssid_len = 0;
    u8 pwd_len = 0;
    u8 has_ssid = 0;

    if (bl_wifi_config_active) {
        return bl_ble_send_error(BL_CMD_WIFI_CONFIG, frame->seq, BL_ERR_PROTO_BUSY);
    }
    if (bl_wifi_scan_active) {
        return bl_ble_send_error(BL_CMD_WIFI_CONFIG, frame->seq, BL_ERR_WIFI_BUSY);
    }

    while (bl_tlv_read_next(frame->data, frame->data_len, &offset, &type, &len, &value)) {
        if (type == BL_TLV_SSID) {
            if (bl_copy_tlv_string(ssid, sizeof(ssid), value, len)) {
                return bl_ble_send_error(BL_CMD_WIFI_CONFIG, frame->seq, BL_ERR_PROTO_PARAM_INVALID);
            }
            ssid_len = (u8)len;
            log_info("[BL_WIFI] rx ssid_len=%u hex:\n", len);
            log_info_hexdump((u8 *)value, len);
            has_ssid = 1;
        } else if (type == BL_TLV_PASSWORD) {
            if (len > 63 || bl_copy_tlv_string(pwd, sizeof(pwd), value, len)) {
                return bl_ble_send_error(BL_CMD_WIFI_CONFIG, frame->seq, BL_ERR_PROTO_PARAM_INVALID);
            }
            pwd_len = (u8)len;
        }
    }

    if (!has_ssid || !ssid_len) {
        log_info("bl_wifi_config missing ssid, seq=%d\n", frame->seq);
        return bl_ble_send_error(BL_CMD_WIFI_CONFIG, frame->seq, BL_ERR_PROTO_PARAM_MISSING);
    }
    if (pwd_len && pwd_len < 8) {
        log_info("[BL_WIFI] invalid WPA/WPA2 password length=%u\n", pwd_len);
        return bl_ble_send_error(BL_CMD_WIFI_CONFIG, frame->seq, BL_ERR_PROTO_PARAM_INVALID);
    }

    memcpy(bl_wifi_ssid, ssid, sizeof(bl_wifi_ssid));
    memcpy(bl_wifi_pwd, pwd, sizeof(bl_wifi_pwd));
    bl_wifi_ssid_len = ssid_len;
    bl_wifi_pwd_len = pwd_len;
    bl_wifi_config_seq = frame->seq;
    bl_wifi_config_active = 1;
    bl_wifi_connected = 0;
    bl_wifi_config_state = BL_WIFI_STATE_CONFIG_RECEIVED;
    bl_wifi_attempt_transition_seen = 0;
    bl_start_wifi_config_poll();

    log_info("[BL_WIFI] config received seq=%d ssid_len=%d pwd_len=%d\n",
             frame->seq, bl_wifi_ssid_len, bl_wifi_pwd_len);
    bl_ble_send_result(BL_CMD_WIFI_CONFIG, frame->seq, BL_RESULT_PROCESSING);
    bl_schedule_wifi_connect();
    return 0;
}
static int bl_send_wifi_scan_result(u8 seq, u8 result)
{
    u8 payload[BL_TLV_MAX_PAYLOAD];
    u8 item[72];
    struct bl_tlv_builder builder;
    struct bl_tlv_builder item_builder;
    struct wifi_scan_ssid_info *ssid_info = NULL;
    int ssid_num = 0;
    u8 sent = 0;
    u16 count_value_offset;

    bl_tlv_builder_init(&builder, payload, sizeof(payload));
    bl_tlv_append_tlv_u8(&builder, BL_TLV_RESULT_CODE, result);
    bl_tlv_append_tlv_u16(&builder, BL_TLV_WIFI_COUNT, 0);
    count_value_offset = builder.len - 2;

    if (result == BL_RESULT_SUCCESS) {
        ssid_num = get_wifi_scan_ssid_info(&ssid_info);
        for (int i = 0; i < ssid_num && ssid_info; i++) {
            u8 ssid_len = ssid_info[i].ssid_len;

            if (ssid_len > 32) {
                ssid_len = 32;
            }

            bl_tlv_builder_init(&item_builder, item, sizeof(item));
            bl_tlv_append_tlv_block(&item_builder, BL_TLV_SSID, ssid_info[i].ssid, ssid_len);
            bl_tlv_append_tlv_u8(&item_builder, BL_TLV_RSSI, (u8)ssid_info[i].rssi);
            bl_tlv_append_tlv_u8(&item_builder, BL_TLV_SECURITY, bl_wifi_security_map(ssid_info[i].auth_mode));
            if (builder.len + item_builder.len + 3 > builder.cap) {
                break;
            }
            bl_tlv_append_tlv_block(&builder, BL_TLV_WIFI_ITEM, item, item_builder.len);
            sent++;
        }
    }

    payload[count_value_offset] = 0;
    payload[count_value_offset + 1] = sent;
    if (ssid_info) {
        free(ssid_info);
    }

    return bl_ble_send_frame(BL_CMD_WIFI_SCAN, seq, payload, builder.len);
}

static void bl_wifi_scan_timeout_cb(void *priv)
{
    u8 seq = bl_wifi_scan_seq;

    bl_wifi_scan_timer = 0;
    if (!bl_wifi_scan_active) {
        return;
    }
    bl_wifi_scan_active = 0;
    bl_send_wifi_scan_result(seq, BL_RESULT_SUCCESS);
}

static int bl_process_wifi_scan(const struct bl_tlv_frame *frame)
{
    int ret;

    if (bl_wifi_scan_timer) {
        sys_timeout_del(bl_wifi_scan_timer);
        bl_wifi_scan_timer = 0;
    }

    bl_wifi_scan_active = 1;
    bl_wifi_scan_seq = frame->seq;
    bl_ble_send_result(BL_CMD_WIFI_SCAN, frame->seq, BL_RESULT_PROCESSING);
    ret = wifi_scan_req();
    if (ret) {
        log_info("wifi_scan_req busy/fail:%d\n", ret);
        bl_wifi_scan_active = 0;
        return bl_ble_send_error(BL_CMD_WIFI_SCAN, frame->seq, BL_ERR_WIFI_BUSY);
    }
    bl_wifi_scan_timer = sys_timeout_add(NULL, bl_wifi_scan_timeout_cb, BL_WIFI_SCAN_DELAY_MS);
    return 0;
}

static int bl_get_saved_wifi(char *ssid, u16 ssid_size)
{
    char pwd[WIFI_PWD_MAX_LEN + 1] = {0};

    return wifi_credentials_read(ssid, ssid_size, pwd, sizeof(pwd));
}

static int bl_process_get_saved_wifi(const struct bl_tlv_frame *frame)
{
    u8 payload[64];
    u8 item[40];
    char ssid[WIFI_SSID_MAX_LEN + 1] = {0};
    struct bl_tlv_builder builder;
    struct bl_tlv_builder item_builder;
    u16 count_value_offset;
    u8 count = 0;

    bl_tlv_builder_init(&builder, payload, sizeof(payload));
    bl_tlv_append_tlv_u8(&builder, BL_TLV_RESULT_CODE, BL_RESULT_SUCCESS);
    bl_tlv_append_tlv_u16(&builder, BL_TLV_WIFI_COUNT, 0);
    count_value_offset = builder.len - 2;

    if (!bl_get_saved_wifi(ssid, sizeof(ssid))) {
        bl_tlv_builder_init(&item_builder, item, sizeof(item));
        bl_tlv_append_tlv_string(&item_builder, BL_TLV_SSID, ssid);
        if (!bl_tlv_append_tlv_block(&builder, BL_TLV_WIFI_ITEM, item, item_builder.len)) {
            count = 1;
        }
    }

    payload[count_value_offset] = 0;
    payload[count_value_offset + 1] = count;
    log_info("[BL_WIFI] get saved wifi count=%u ssid=%s\n", count, count ? ssid : "(none)");
    return bl_ble_send_frame(BL_CMD_GET_SAVED_WIFI, frame->seq, payload, builder.len);
}

static void bl_clear_saved_wifi_cb(void *priv)
{
    int ret;
    u8 seq = bl_wifi_clear_seq;

    (void)priv;
    bl_wifi_clear_timer = 0;
    ret = wifi_credentials_clear();
    bl_ble_send_result(BL_CMD_DELETE_SAVED_WIFI, seq,
                       ret ? BL_ERR_DEV_STORAGE_FAIL : BL_RESULT_SUCCESS);
}

static int bl_process_delete_saved_wifi(const struct bl_tlv_frame *frame)
{
    if (bl_wifi_config_active || bl_wifi_clear_timer) {
        return bl_ble_send_error(BL_CMD_DELETE_SAVED_WIFI, frame->seq, BL_ERR_PROTO_BUSY);
    }

    bl_wifi_clear_seq = frame->seq;
    bl_ble_send_result(BL_CMD_DELETE_SAVED_WIFI, frame->seq, BL_RESULT_PROCESSING);
    bl_wifi_clear_timer = sys_timeout_add_to_task("app_core", NULL,
                                                  bl_clear_saved_wifi_cb, 1);
    if (!bl_wifi_clear_timer) {
        return bl_ble_send_error(BL_CMD_DELETE_SAVED_WIFI, frame->seq,
                                 BL_ERR_DEV_QUEUE_FULL);
    }
    return 0;
}

static int bl_process_bt_music_control(const struct bl_tlv_frame *frame)
{
    u16 offset = 0;
    u8 type;
    u16 len;
    const u8 *value;
    u8 enable = 1;
    u8 payload[8];
    u8 result;
    struct bl_tlv_builder builder;

    while (bl_tlv_read_next(frame->data, frame->data_len, &offset, &type, &len, &value)) {
        if (type == BL_TLV_BT_MUSIC_ENABLED && len == 1) {
            enable = value[0] ? 1 : 0;
        }
    }

#ifdef CONFIG_BT_ENABLE
    bt_music_set_enable(enable);
    bl_bt_music_enabled = enable;
    result = BL_RESULT_SUCCESS;
#else
    enable = 0;
    bl_bt_music_enabled = 0;
    result = BL_ERR_DEV_STATE_INVALID;
#endif

    bl_tlv_builder_init(&builder, payload, sizeof(payload));
    bl_tlv_append_tlv_u8(&builder, BL_TLV_RESULT_CODE, result);
    bl_tlv_append_tlv_u8(&builder, BL_TLV_BT_MUSIC_ENABLED, bl_bt_music_enabled);
    return bl_ble_send_frame(BL_CMD_BT_MUSIC_CONTROL, frame->seq, payload, builder.len);
}

static int bl_process_frame(const struct bl_tlv_frame *frame)
{
    switch (frame->cmd) {
    case BL_CMD_PING:
        return bl_process_ping(frame);
    case BL_CMD_QUERY_STATUS:
        return bl_process_query_status(frame);
    case BL_CMD_QUERY_RADAR:
        return bl_process_query_radar(frame);
    case BL_CMD_START_CONTINUOUS:
        return bl_process_start_continuous(frame);
    case BL_CMD_STOP_CONTINUOUS:
        return bl_process_stop_continuous(frame);
    case BL_CMD_WIFI_CONFIG:
        return bl_process_wifi_config(frame);
    case BL_CMD_WIFI_SCAN:
        return bl_process_wifi_scan(frame);
    case BL_CMD_GET_SAVED_WIFI:
        return bl_process_get_saved_wifi(frame);
    case BL_CMD_DELETE_SAVED_WIFI:
        return bl_process_delete_saved_wifi(frame);
    case BL_CMD_BT_MUSIC_CONTROL:
        return bl_process_bt_music_control(frame);
    default:
        return bl_ble_send_error(BL_CMD_ERROR_RESP, frame->seq, BL_ERR_PROTO_CMD_UNKNOWN);
    }
}

static int bl_tlv_handle_rx(const u8 *data, u16 len)
{
    struct bl_tlv_frame frame;
    int ret;

    ret = bl_tlv_parser_input(&bl_parser, data, len, &frame);
    if (ret < 0) {
        bl_ble_send_error(BL_CMD_ERROR_RESP, 0, (u8)(-ret));
        return 1;
    }

    while (ret > 0) {
        log_info("bl_rx cmd=0x%02x,seq=%d,len=%d\n", frame.cmd, frame.seq, frame.data_len);
        bl_process_frame(&frame);
        ret = bl_tlv_parser_input(&bl_parser, NULL, 0, &frame);
        if (ret < 0) {
            bl_ble_send_error(BL_CMD_ERROR_RESP, 0, (u8)(-ret));
            return 1;
        }
    }

    return 1;
}

static int bl_wifi_config_result_notify(int event)
{
    if (!bl_wifi_config_active) {
        return 0;
    }

    if (event == NET_EVENT_CONNECTED) {
        bl_schedule_wifi_persist();
        return 1;
    } else if (event == NET_CONNECT_TIMEOUT_NOT_FOUND_SSID) {
        bl_wifi_config_state = BL_WIFI_STATE_FAILED;
        return bl_send_wifi_config_final(BL_ERR_WIFI_SSID_NOT_FOUND, 0);
    } else if (event == NET_CONNECT_ASSOCIAT_FAIL) {
        bl_wifi_config_state = BL_WIFI_STATE_FAILED;
        return bl_send_wifi_config_final(BL_ERR_WIFI_WRONG_PASSWORD, 0);
    } else if (event == NET_CONNECT_ASSOCIAT_TIMEOUT) {
        bl_wifi_config_state = BL_WIFI_STATE_FAILED;
        return bl_send_wifi_config_final(BL_ERR_WIFI_CONNECT_TIMEOUT, 0);
    } else {
        return 1;
    }
}

#endif

/* LISTING_END */
/*
 * @section ATT Write
 *
 * @text The only valid ATT write in this example is to the Client Characteristic Configuration, which configures notification
 * and indication. If the ATT handle matches the client configuration handle, the new configuration value is stored and used
 * in the heartbeat handler to decide if a new value should be sent. See Listing attWrite.
 */

/* LISTING_START(attWrite): ATT Write */
static int att_write_callback(hci_con_handle_t connection_handle, uint16_t att_handle, uint16_t transaction_mode, uint16_t offset, uint8_t *buffer, uint16_t buffer_size)
{
    int result = 0;
    u16 tmp16;
    u16 handle = att_handle;
    log_info("write_callback, handle= 0x%04x,size = %d\n", handle, buffer_size);

    switch (handle) {

    case ATT_CHARACTERISTIC_2a00_01_VALUE_HANDLE:
        break;

    case ATT_CHARACTERISTIC_ae82_01_CLIENT_CONFIGURATION_HANDLE:
    case ATT_CHARACTERISTIC_DEVICE_INFO_CLIENT_CONFIGURATION_HANDLE:
    case ATT_CHARACTERISTIC_RADAR_STREAM_CLIENT_CONFIGURATION_HANDLE:
    case ATT_CHARACTERISTIC_RADAR_STATUS_CLIENT_CONFIGURATION_HANDLE:
        set_ble_work_state(BLE_ST_NOTIFY_IDICATE);
        check_connetion_updata_deal();
        log_info("\n------write ccc:%04x,%02x\n", handle, buffer[0]);
        att_set_ccc_config(handle, buffer[0]);
#if defined(CONFIG_BLUE_BLE_TLV_ENABLE) && CONFIG_BLUE_BLE_TLV_ENABLE
        if (handle == ATT_CHARACTERISTIC_ae82_01_CLIENT_CONFIGURATION_HANDLE) {
            bl_notify_ae82_enabled = !!(buffer[0] & 0x01);
        } else if (handle == ATT_CHARACTERISTIC_RADAR_STREAM_CLIENT_CONFIGURATION_HANDLE) {
            bl_notify_radar_stream_enabled = !!(buffer[0] & 0x01);
        } else if (handle == ATT_CHARACTERISTIC_RADAR_STATUS_CLIENT_CONFIGURATION_HANDLE) {
            bl_notify_radar_status_enabled = !!(buffer[0] & 0x01);
        }
        if (buffer[0] & 0x01) {
            log_info("[BL_RADAR] notify enabled handle=%04x ae82=%u stream=%u status=%u\n",
                     handle, bl_notify_ae82_enabled,
                     bl_notify_radar_stream_enabled,
                     bl_notify_radar_status_enabled);
        } else {
            log_info("[BL_RADAR] notify disabled handle=%04x ae82=%u stream=%u status=%u\n",
                     handle, bl_notify_ae82_enabled,
                     bl_notify_radar_stream_enabled,
                     bl_notify_radar_status_enabled);
        }
#endif
        user_buf_offset = 0;
        user_data_size = 0;
        memset(user_buf, 0, sizeof(user_buf));
        complete = 0;
        break;

    case ATT_CHARACTERISTIC_ae81_01_VALUE_HANDLE:
        printf("\n-ae81_rx(%d):", buffer_size);
        printf_buf(buffer, buffer_size);

#if defined(CONFIG_BLUE_BLE_TLV_ENABLE) && CONFIG_BLUE_BLE_TLV_ENABLE
        if (bl_parser.len || (buffer_size >= 2 && buffer[0] == BL_TLV_SOF1 && buffer[1] == BL_TLV_SOF2)) {
            bl_tlv_handle_rx(buffer, buffer_size);
            break;
        }
#endif

        if (!user_buf_offset) {
            if (buffer[0] == 'J' && buffer[1] == 'L' && buffer[4] == 0x10 && buffer[5] == 0x01) {
                user_data_size = (buffer[2] << 8) + buffer[3];
                user_buf_offset += buffer_size;
                if (buffer_size < sizeof(user_buf) && user_data_size < 32 + 64 + 24) {
                    memcpy(user_buf, buffer, buffer_size);
                    check_net_info_if_recv_complete();
                    break;
                }
            }
        } else {
            if (user_buf_offset + buffer_size < sizeof(user_buf)) {
                memcpy(user_buf + user_buf_offset, buffer, buffer_size);
                user_buf_offset += buffer_size;
                if (user_buf_offset < user_data_size + 7) {
                    break;
                }
                check_net_info_if_recv_complete();
                break;
            }
        }

        puts("error : bt net config fail !!!\n");

        user_buf_offset = 0;
        user_data_size = 0;
        memset(user_buf, 0, sizeof(user_buf));
        app_send_user_data(ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE, rsp_cmd2, sizeof(rsp_cmd2), ATT_OP_AUTO_READ_CCC);
        break;

    default:
        break;
    }

    return 0;
}

static int app_send_user_data(u16 handle, const u8 *data, u16 len, u8 handle_type)
{
    u32 ret = APP_BLE_NO_ERROR;

    if (!con_handle) {
        return APP_BLE_OPERATION_ERROR;
    }

    os_mutex_pend(&mutex, 0);

    if (!att_get_ccc_config(handle + 1)) {
        log_info("fail,no write ccc!!!,%04x\n", handle + 1);
        os_mutex_post(&mutex);
        return APP_BLE_NO_WRITE_CCC;
    }

    ret = ble_user_cmd_prepare(BLE_CMD_ATT_SEND_DATA, 4, handle, data, len, handle_type);
    if (ret == BLE_BUFFER_FULL) {
        ret = APP_BLE_BUFF_FULL;
    }

    os_mutex_post(&mutex);

    if (ret) {
        log_info("app_send_fail:%d !!!!!!\n", ret);
    }
    return ret;
}

//------------------------------------------------------
static int make_set_adv_data(void)
{
    u8 offset = 0;
    u8 *buf = adv_data;

    /* offset += make_eir_packet_val(&buf[offset], offset, HCI_EIR_DATATYPE_FLAGS, 0x18, 1); */
    /* offset += make_eir_packet_val(&buf[offset], offset, HCI_EIR_DATATYPE_FLAGS, 0x1A, 1); */
    offset += make_eir_packet_val(&buf[offset], offset, HCI_EIR_DATATYPE_FLAGS, 0x06, 1);
    offset += make_eir_packet_data(&buf[offset], offset,
                                   HCI_EIR_DATATYPE_COMPLETE_128BIT_SERVICE_UUIDS,
                                   (u8 *)bl_device_config_service_uuid,
                                   sizeof(bl_device_config_service_uuid));
    if (offset + 2 < ADV_RSP_PACKET_MAX) {
        u8 name_len = gap_device_name_len;
        u8 vaild_len = ADV_RSP_PACKET_MAX - (offset + 2);
        if (name_len > vaild_len) {
            name_len = vaild_len;
        }
        offset += make_eir_packet_data(&buf[offset], offset,
                                       HCI_EIR_DATATYPE_SHORTENED_LOCAL_NAME,
                                       (u8 *)gap_device_name,
                                       name_len);
    }

    if (offset > ADV_RSP_PACKET_MAX) {
        puts("***adv_data overflow!!!!!!\n");
        return -1;
    }
    log_info("adv_data(%d):", offset);
    log_info_hexdump(buf, offset);
    ble_user_cmd_prepare(BLE_CMD_ADV_DATA, 2, offset, buf);
    return 0;
}

static int make_set_rsp_data(void)
{
    u8 offset = 0;
    u8 *buf = scan_rsp_data;

    u8 name_len = gap_device_name_len;
    u8 vaild_len = ADV_RSP_PACKET_MAX - (offset + 2);
    if (name_len > vaild_len) {
        name_len = vaild_len;
    }
    offset += make_eir_packet_data(&buf[offset], offset, HCI_EIR_DATATYPE_COMPLETE_LOCAL_NAME, (void *)gap_device_name, name_len);

    if (offset > ADV_RSP_PACKET_MAX) {
        puts("***rsp_data overflow!!!!!!\n");
        return -1;
    }

    log_info("rsp_data(%d):", offset);
    log_info_hexdump(buf, offset);
    ble_user_cmd_prepare(BLE_CMD_RSP_DATA, 2, offset, buf);
    return 0;
}

//骞挎挱鍙傛暟璁剧疆
static void advertisements_setup_init()
{
    uint8_t adv_type = ADV_IND;
    uint8_t adv_channel = ADV_CHANNEL_ALL;
    int   ret = 0;

    ble_user_cmd_prepare(BLE_CMD_ADV_PARAM, 3, ADV_INTERVAL_MIN, adv_type, adv_channel);//真正把广播交给协议栈开启

    ret |= make_set_adv_data();
    ret |= make_set_rsp_data();

    if (ret) {
        puts("advertisements_setup_init fail !!!!!!\n");
        return;
    }
}

#define PASSKEY_ENTER_ENABLE      0 //杈撳叆passkey浣胯兘锛屽彲淇敼passkey
//閲嶈passkey鍥炶皟鍑芥暟锛屽湪杩欓噷鍙互閲嶆柊璁剧疆passkey
//passkey涓?涓暟瀛楃粍鎴愶紝鍗佷竾浣嶃€佷竾浣嶃€傘€傘€傘€備釜浣?鍚勮〃绀轰竴涓暟瀛?楂樹綅涓嶅涓?
static void reset_passkey_cb(u32 *key)
{
#if 1
    u32 newkey = rand32();//鑾峰彇闅忔満鏁?
    newkey &= 0xfffff;
    if (newkey > 999999) {
        newkey = newkey - 999999; //涓嶈兘澶т簬999999
    }
    *key = newkey; //灏忎簬鎴栫瓑浜庡叚浣嶆暟
    printf("set new_key= %06u\n", *key);
#else
    *key = 123456; //for debug
#endif
}

extern void reset_PK_cb_register(void (*reset_pk)(u32 *));
void ble_sm_setup_init(io_capability_t io_type, u8 auth_req, uint8_t min_key_size, u8 security_en)
{
    //setup SM: Display only
    sm_init();
    sm_set_io_capabilities(io_type);
    sm_set_authentication_requirements(auth_req);
    sm_set_encryption_key_size_range(min_key_size, 16);
    sm_set_request_security(security_en);
    sm_event_callback_set(&cbk_sm_packet_handler);

    if (io_type == IO_CAPABILITY_DISPLAY_ONLY) {
        reset_PK_cb_register(reset_passkey_cb);
    }
}

extern void le_device_db_init(void);
void ble_profile_init(void)
{
    printf("ble profile init\n");
    le_device_db_init();

#if PASSKEY_ENTER_ENABLE
    ble_sm_setup_init(IO_CAPABILITY_DISPLAY_ONLY, SM_AUTHREQ_BONDING | SM_AUTHREQ_MITM_PROTECTION, 7, TCFG_BLE_SECURITY_EN);
#else
    ble_sm_setup_init(IO_CAPABILITY_NO_INPUT_NO_OUTPUT, SM_AUTHREQ_BONDING | SM_AUTHREQ_MITM_PROTECTION, 7, TCFG_BLE_SECURITY_EN);
#endif

    /* setup ATT server */
    att_server_init(profile_data, att_read_callback, att_write_callback);
    att_server_register_packet_handler(cbk_packet_handler);
    /* gatt_client_register_packet_handler(packet_cbk); */

    // register for HCI events
    hci_event_callback_set(&cbk_packet_handler);
    /* ble_l2cap_register_packet_handler(packet_cbk); */
    /* sm_event_packet_handler_register(packet_cbk); */
    le_l2cap_register_packet_handler(&cbk_packet_handler);
    ble_profile_ready = 1;
}

static int set_adv_enable(void *priv, u32 en)
{
    ble_state_e next_state, cur_state;

    if (!adv_ctrl_en && en) {
        return APP_BLE_OPERATION_ERROR;
    }

    if (con_handle) {
        return APP_BLE_OPERATION_ERROR;
    }

    if (en) {
        next_state = BLE_ST_ADV;
    } else {
        next_state = BLE_ST_IDLE;
    }

    cur_state =  get_ble_work_state();
    switch (cur_state) {
    case BLE_ST_ADV:
    case BLE_ST_IDLE:
    case BLE_ST_INIT_OK:
    case BLE_ST_NULL:
    case BLE_ST_DISCONN:
        break;
    default:
        return APP_BLE_OPERATION_ERROR;
        break;
    }

    if (cur_state == next_state) {
        return APP_BLE_NO_ERROR;
    }
    log_info("adv_en:%d\n", en);
    set_ble_work_state(next_state);
    if (en) {
        advertisements_setup_init(); //进入 BLE 广播配置了
    }
    ble_user_cmd_prepare(BLE_CMD_ADV_ENABLE, 1, en);
    return APP_BLE_NO_ERROR;
}

static int ble_disconnect(void *priv)
{
    if (con_handle) {
        if (BLE_ST_SEND_DISCONN != get_ble_work_state()) {
            log_info(">>>ble send disconnect\n");
            set_ble_work_state(BLE_ST_SEND_DISCONN);
            ble_user_cmd_prepare(BLE_CMD_DISCONNECT, 1, con_handle);
        } else {
            log_info(">>>ble wait disconnect...\n");
        }
        return APP_BLE_NO_ERROR;
    } else {
        return APP_BLE_OPERATION_ERROR;
    }
}

static int get_buffer_vaild_len(void *priv)
{
    u32 vaild_len = 0;
    ble_user_cmd_prepare(BLE_CMD_ATT_VAILD_LEN, 1, &vaild_len);
    return vaild_len;
}

static int app_send_user_data_do(void *priv, u8 *data, u16 len)
{
#if PRINT_DMA_DATA_EN
    if (len < 128) {
        log_info("-le_tx(%d):");
        log_info_hexdump(data, len);
    }
#endif
    return app_send_user_data(ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE, data, len, ATT_OP_AUTO_READ_CCC);
}

static int app_send_user_data_check(u16 len)
{
    u32 buf_space = get_buffer_vaild_len(0);
    if (len <= buf_space) {
        return 1;
    }
    return 0;
}

static int regiest_wakeup_send(void *priv, void *cbk)
{
    ble_resume_send_wakeup = cbk;
    return APP_BLE_NO_ERROR;
}

static int regiest_recieve_cbk(void *priv, void *cbk)
{
    channel_priv = (u32)priv;
    app_recieve_callback = cbk;
    return APP_BLE_NO_ERROR;
}

static int regiest_state_cbk(void *priv, void *cbk)
{
    channel_priv = (u32)priv;
    app_ble_state_callback = cbk;
    return APP_BLE_NO_ERROR;
}

void bt_ble_adv_enable(u8 enable)
{
    set_adv_enable(0, enable);
}

static void ble_module_enable(u8 en)  //BLE 模块的总开关函数 static 表示：这个函数只能在它所在的这个 .c 文件内部使用
{   //其它 .c 文件不能直接：ble_module_enable(1);
    os_mutex_pend(&mutex, 0);   //加锁先把 mutex 锁住
    log_info("mode_en:%d\n", en);
    if (en) {
        extern u8 get_ble_gatt_role(void);
        if (1 == get_ble_gatt_role()) { //查询当前 BLE 协议栈的 GATT 角色。
            ble_stack_gatt_role(0);
            // register for HCI events
            hci_event_callback_set(&cbk_packet_handler);
            le_l2cap_register_packet_handler(&cbk_packet_handler);
        }
        complete = 0;
        adv_ctrl_en = 1;  //允许控制广播
        bt_ble_adv_enable(1);//广播开启链路
    } else {
        if (con_handle) {//当前有没有手机和 BLE 建立连接。
            if (complete) {
                os_mutex_post(&mutex);
                return;
            }
            adv_ctrl_en = 0;
            ble_disconnect(NULL);
        } else {
            bt_ble_adv_enable(0);
            adv_ctrl_en = 0;
        }
        complete = 0;  //1时手机端的配网数据已经接收完整，设备正在处理这次配网。
    }
    os_mutex_post(&mutex);//释放 mutex
}

static const char ble_ext_name[] = "(BLE)";

void bt_ble_init(void)
{
    static u8 ble_inited;

    if (!ble_profile_ready) {
        log_info("***** ble_init deferred: profile not ready******\n");
        return;
    }

    if (ble_inited) {
        log_info("***** ble_init already done******\n");
        return;
    }
    ble_inited = 1;

    log_info("***** ble_init******\n");
    const char *name_p = bt_get_local_name();
    u8 ext_name_len = sizeof(ble_ext_name) - 1;

    if (!os_mutex_valid(&mutex)) {
        os_mutex_create(&mutex);//准备一个互斥锁 mutex
    }

    gap_device_name_len = strlen(name_p);
    if (gap_device_name_len > BT_NAME_LEN_MAX - ext_name_len) {
        gap_device_name_len = BT_NAME_LEN_MAX - ext_name_len;
    }

    // 增加后缀，区分名字
    memset(gap_device_name, 0, sizeof(gap_device_name));//设备名数组清零
    memcpy(gap_device_name, name_p, gap_device_name_len);//基础名字复制进去
    memcpy(&gap_device_name[gap_device_name_len], ble_ext_name, ext_name_len);//在基础名字后面追加后缀
    gap_device_name_len += ext_name_len;

    log_info("ble name(%d): %s \n", gap_device_name_len, gap_device_name);

    set_ble_work_state(BLE_ST_INIT_OK);//把 BLE 状态设置成“初始化 OK”
    ble_module_enable(1);
}

static void stack_exit(void)
{
    ble_module_enable(0);
    /* set_ble_work_state(BLE_ST_SEND_STACK_EXIT); */
    /* ble_user_cmd_prepare(BLE_CMD_STACK_EXIT, 1, 0); */
    /* set_ble_work_state(BLE_ST_STACK_EXIT_COMPLETE); */
}

void bt_ble_exit(void)
{
    log_info("***** ble_exit******\n");

    stack_exit();
}

void ble_app_disconnect(void)
{
    ble_disconnect(NULL);
}

void ble_cfg_net_result_notify(int event)
{
#if defined(CONFIG_BLUE_BLE_TLV_ENABLE) && CONFIG_BLUE_BLE_TLV_ENABLE
    if (bl_wifi_config_result_notify(event)) {
        return;
    }
#endif

    if (!complete) {
        return;
    }

    if (event == NET_CONNECT_TIMEOUT_NOT_FOUND_SSID) {
        app_send_user_data(ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE, rsp_cmd3, sizeof(rsp_cmd3), ATT_OP_AUTO_READ_CCC);
    } else if (event == NET_CONNECT_ASSOCIAT_FAIL) {
        app_send_user_data(ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE, rsp_cmd4, sizeof(rsp_cmd4), ATT_OP_AUTO_READ_CCC);
    } else if (event == NET_EVENT_CONNECTED) {
        app_send_user_data(ATT_CHARACTERISTIC_ae82_01_VALUE_HANDLE, rsp_cmd0, sizeof(rsp_cmd0), ATT_OP_AUTO_READ_CCC);
        complete = 0;
#if !CONFIG_POWER_ON_ENABLE_BLE
        sys_timeout_add(0, (void (*)(void *))ble_module_enable, 100);
#endif
    }
}

static const struct ble_server_operation_t mi_ble_operation = {
    .adv_enable = set_adv_enable,
    .disconnect = ble_disconnect,
    .get_buffer_vaild = get_buffer_vaild_len,
    .send_data = (void *)app_send_user_data_do,
    .regist_wakeup_send = regiest_wakeup_send,
    .regist_recieve_cbk = regiest_recieve_cbk,
    .regist_state_cbk = regiest_state_cbk,
};

void ble_get_server_operation_table(struct ble_server_operation_t **interface_pt)
{
    *interface_pt = (void *)&mi_ble_operation;
}

#endif
