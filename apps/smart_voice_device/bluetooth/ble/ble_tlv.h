#ifndef BLE_BL_TLV_H
#define BLE_BL_TLV_H

#include <stdint.h>
#include <stddef.h>

#define BL_TLV_SOF1                    0xAA
#define BL_TLV_SOF2                    0x55
#define BL_TLV_VERSION                 0x01

#define BL_TLV_MAX_PAYLOAD             256
#define BL_TLV_PARSER_BUF_SIZE         384

enum bl_tlv_command {
    BL_CMD_PING = 0x01,

    BL_CMD_QUERY_STATUS = 0x10,
    BL_CMD_QUERY_RADAR = 0x12,
    BL_CMD_START_CONTINUOUS = 0x14,
    BL_CMD_STOP_CONTINUOUS = 0x16,
    BL_CMD_RADAR_SLEEP_QUERY = 0x17,
    BL_CMD_CONTINUOUS_PUSH = 0x18,
    BL_CMD_DEVICE_INFO_PUSH = 0x19,
    BL_CMD_RADAR_STATUS_PUSH = 0x1A,

    BL_CMD_WIFI_SCAN = 0x20,
    BL_CMD_WIFI_CONFIG = 0x22,
    BL_CMD_GET_SAVED_WIFI = 0x24,
    BL_CMD_DELETE_SAVED_WIFI = 0x26,

    BL_CMD_BT_MUSIC_CONTROL = 0x30,

    BL_CMD_ERROR_RESP = 0x7E,
};

enum bl_tlv_type {
    BL_TLV_RESULT_CODE = 0x02,
    BL_TLV_TIMESTAMP = 0x04,
    BL_TLV_PROTOCOL_VERSION = 0x05,
    BL_TLV_DEVICE_SN = 0x06,
    BL_TLV_FIRMWARE_VERSION = 0x07,
    BL_TLV_DEVICE_TYPE = 0x08,
    BL_TLV_MAC_ADDRESS = 0x09,

    BL_TLV_HEART_RATE_X10 = 0x10,
    BL_TLV_BREATH_RATE_X10 = 0x11,
    BL_TLV_PRESENCE = 0x12,
    BL_TLV_MOTION = 0x13,
    BL_TLV_SLEEP_STATE = 0x14,
    BL_TLV_DISTANCE_CM = 0x15,
    BL_TLV_POS_X_MM = 0x16,
    BL_TLV_POS_Y_MM = 0x17,
    BL_TLV_POS_Z_MM = 0x18,
    BL_TLV_BODY_MOVEMENT = 0x19,

    BL_TLV_SSID = 0x20,
    BL_TLV_PASSWORD = 0x21,
    BL_TLV_WIFI_COUNT = 0x22,
    BL_TLV_WIFI_ITEM = 0x23,
    BL_TLV_RSSI = 0x24,
    BL_TLV_SECURITY = 0x25,

    BL_TLV_INTERVAL_MS = 0x31,
    BL_TLV_RADAR_SLEEP_ENABLED = 0x32,
    BL_TLV_DEVICE_STATUS = 0x33,
    BL_TLV_WIFI_STATUS = 0x34,
    BL_TLV_MQTT_STATUS = 0x35,
    BL_TLV_RADAR_SLEEP_STATUS = 0x36,
    BL_TLV_BT_MUSIC_ENABLED = 0x37,

    BL_TLV_IP_ADDRESS = 0x41,
    BL_TLV_WIFI_CONFIGURED = 0x42,
    BL_TLV_WIFI_CONNECTED = 0x43,
    BL_TLV_ECHO_CONTENT = 0x44,

    BL_TLV_HEART_WAVEFORM = 0x60,
    BL_TLV_BREATH_WAVEFORM = 0x61,
};

enum bl_tlv_result_code {
    BL_RESULT_SUCCESS = 0x00,
    BL_RESULT_PROCESSING = 0x01,

    BL_ERR_PROTO_CMD_UNKNOWN = 0x13,
    BL_ERR_PROTO_PARAM_MISSING = 0x14,
    BL_ERR_PROTO_PARAM_INVALID = 0x15,
    BL_ERR_PROTO_BUSY = 0x16,
    BL_ERR_PROTO_FRAME_TOO_LARGE = 0x18,

    BL_ERR_WIFI_SCAN_TIMEOUT = 0x20,
    BL_ERR_WIFI_SSID_NOT_FOUND = 0x21,
    BL_ERR_WIFI_WRONG_PASSWORD = 0x22,
    BL_ERR_WIFI_CONNECT_TIMEOUT = 0x23,
    BL_ERR_WIFI_SIGNAL_WEAK = 0x25,
    BL_ERR_WIFI_BUSY = 0x26,

    BL_ERR_DEV_STATE_INVALID = 0x40,
    BL_ERR_DEV_STORAGE_FAIL = 0x41,
    BL_ERR_DEV_QUEUE_FULL = 0x42,
};

enum bl_tlv_device_status {
    BL_DEV_WIFI_DISCONNECTED = 0x10,
    BL_DEV_WIFI_CONNECTING = 0x11,
    BL_DEV_WIFI_CONNECTED = 0x12,
    BL_DEV_WIFI_FAILED = 0x13,
};

struct bl_tlv_frame {
    uint8_t version;
    uint8_t cmd;
    uint8_t seq;
    uint16_t data_len;
    uint8_t data[BL_TLV_MAX_PAYLOAD];
};

struct bl_tlv_parser {
    uint8_t buf[BL_TLV_PARSER_BUF_SIZE];
    uint16_t len;
};

struct bl_tlv_builder {
    uint8_t *buf;
    uint16_t len;
    uint16_t cap;
};

uint16_t bl_tlv_crc16_ccitt(const uint8_t *data, uint16_t len);

void bl_tlv_parser_reset(struct bl_tlv_parser *parser);
int bl_tlv_parser_input(struct bl_tlv_parser *parser, const uint8_t *data,
                        uint16_t len, struct bl_tlv_frame *out);

int bl_tlv_encode_frame(uint8_t cmd, uint8_t seq, const uint8_t *payload,
                        uint16_t payload_len, uint8_t *out, uint16_t out_len);

void bl_tlv_builder_init(struct bl_tlv_builder *builder, uint8_t *buf, uint16_t cap);
int bl_tlv_append_u8(struct bl_tlv_builder *builder, uint8_t value);
int bl_tlv_append_u16(struct bl_tlv_builder *builder, uint16_t value);
int bl_tlv_append_i16(struct bl_tlv_builder *builder, int16_t value);
int bl_tlv_append_u32(struct bl_tlv_builder *builder, uint32_t value);
int bl_tlv_append_bytes(struct bl_tlv_builder *builder, const uint8_t *data, uint16_t len);
int bl_tlv_append_tlv_u8(struct bl_tlv_builder *builder, uint8_t type, uint8_t value);
int bl_tlv_append_tlv_u16(struct bl_tlv_builder *builder, uint8_t type, uint16_t value);
int bl_tlv_append_tlv_i16(struct bl_tlv_builder *builder, uint8_t type, int16_t value);
int bl_tlv_append_tlv_u32(struct bl_tlv_builder *builder, uint8_t type, uint32_t value);
int bl_tlv_append_tlv_string(struct bl_tlv_builder *builder, uint8_t type, const char *value);
int bl_tlv_append_tlv_block(struct bl_tlv_builder *builder, uint8_t type,
                            const uint8_t *value, uint16_t len);

int bl_tlv_read_next(const uint8_t *data, uint16_t data_len, uint16_t *offset,
                     uint8_t *type, uint16_t *len, const uint8_t **value);
uint16_t bl_tlv_read_be16(const uint8_t *data);
uint32_t bl_tlv_read_be32(const uint8_t *data);

#endif
