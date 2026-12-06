#include "ble_tlv.h"
#include <string.h>

static void bl_tlv_write_be16(uint8_t *out, uint16_t value)
{
    out[0] = (uint8_t)(value >> 8);
    out[1] = (uint8_t)value;
}

uint16_t bl_tlv_read_be16(const uint8_t *data)
{
    return ((uint16_t)data[0] << 8) | data[1];
}

uint32_t bl_tlv_read_be32(const uint8_t *data)
{
    return ((uint32_t)data[0] << 24) |
           ((uint32_t)data[1] << 16) |
           ((uint32_t)data[2] << 8) |
           data[3];
}

uint16_t bl_tlv_crc16_ccitt(const uint8_t *data, uint16_t len)
{
    uint16_t crc = 0xffff;

    for (uint16_t i = 0; i < len; i++)
    {
        crc ^= (uint16_t)data[i] << 8;
        for (uint8_t bit = 0; bit < 8; bit++)
        {
            if (crc & 0x8000)
            {
                crc = (uint16_t)((crc << 1) ^ 0x1021);
            }
            else
            {
                crc <<= 1;
            }
        }
    }

    return crc;
}

void bl_tlv_parser_reset(struct bl_tlv_parser *parser)
{
    if (parser)
    {
        parser->len = 0;
    }
}

static void bl_tlv_parser_drop(struct bl_tlv_parser *parser, uint16_t drop_len)
{
    if (!parser || !drop_len)
    {
        return;
    }
    if (drop_len >= parser->len)
    {
        parser->len = 0;
        return;
    }
    memmove(parser->buf, parser->buf + drop_len, parser->len - drop_len);
    parser->len -= drop_len;
}

int bl_tlv_parser_input(struct bl_tlv_parser *parser, const uint8_t *data,
                        uint16_t len, struct bl_tlv_frame *out)
{
    uint16_t data_len;
    uint16_t full_len;
    uint16_t expected_crc;
    uint16_t actual_crc;

    if (!parser || !out)
    {
        return -BL_ERR_PROTO_PARAM_INVALID;
    }

    if (data && len)
    {
        if (len > sizeof(parser->buf) - parser->len)
        {
            bl_tlv_parser_reset(parser);
            return -BL_ERR_PROTO_FRAME_TOO_LARGE;
        }
        memcpy(parser->buf + parser->len, data, len);
        parser->len += len;
    }

    while (parser->len >= 2)
    {
        if (parser->buf[0] == BL_TLV_SOF1 && parser->buf[1] == BL_TLV_SOF2)
        {
            break;
        }
        bl_tlv_parser_drop(parser, 1);
    }

    if (parser->len < 9)
    {
        return 0;
    }

    data_len = bl_tlv_read_be16(&parser->buf[5]);
    full_len = (uint16_t)(9 + data_len);
    if (data_len > BL_TLV_MAX_PAYLOAD || full_len > sizeof(parser->buf))
    {
        bl_tlv_parser_reset(parser);
        return -BL_ERR_PROTO_FRAME_TOO_LARGE;
    }

    if (parser->len < full_len)
    {
        return 0;
    }

    expected_crc = bl_tlv_read_be16(&parser->buf[full_len - 2]);
    actual_crc = bl_tlv_crc16_ccitt(&parser->buf[2], (uint16_t)(full_len - 4));
    if (expected_crc != actual_crc)
    {
        bl_tlv_parser_drop(parser, 1);
        return -BL_ERR_PROTO_PARAM_INVALID;
    }

    if (parser->buf[2] != BL_TLV_VERSION)
    {
        bl_tlv_parser_drop(parser, full_len);
        return -BL_ERR_PROTO_PARAM_INVALID;
    }

    out->version = parser->buf[2];
    out->cmd = parser->buf[3];
    out->seq = parser->buf[4];
    out->data_len = data_len;
    if (data_len)
    {
        memcpy(out->data, &parser->buf[7], data_len);
    }

    bl_tlv_parser_drop(parser, full_len);
    return 1;
}

int bl_tlv_encode_frame(uint8_t cmd, uint8_t seq, const uint8_t *payload,
                        uint16_t payload_len, uint8_t *out, uint16_t out_len)
{
    uint16_t frame_len = (uint16_t)(9 + payload_len);
    uint16_t crc;

    if (!out || payload_len > BL_TLV_MAX_PAYLOAD || out_len < frame_len)
    {
        return -1;
    }

    out[0] = BL_TLV_SOF1;
    out[1] = BL_TLV_SOF2;
    out[2] = BL_TLV_VERSION;
    out[3] = cmd;
    out[4] = seq;
    bl_tlv_write_be16(&out[5], payload_len);
    if (payload_len && payload)
    {
        memcpy(&out[7], payload, payload_len);
    }

    crc = bl_tlv_crc16_ccitt(&out[2], (uint16_t)(5 + payload_len));
    bl_tlv_write_be16(&out[7 + payload_len], crc);
    return frame_len;
}

void bl_tlv_builder_init(struct bl_tlv_builder *builder, uint8_t *buf, uint16_t cap)
{
    builder->buf = buf;
    builder->len = 0;
    builder->cap = cap;
}

int bl_tlv_append_u8(struct bl_tlv_builder *builder, uint8_t value)
{
    if (!builder || builder->len + 1 > builder->cap)
    {
        return -1;
    }
    builder->buf[builder->len++] = value;
    return 0;
}

int bl_tlv_append_u16(struct bl_tlv_builder *builder, uint16_t value)
{
    if (!builder || builder->len + 2 > builder->cap)
    {
        return -1;
    }
    bl_tlv_write_be16(&builder->buf[builder->len], value);
    builder->len += 2;
    return 0;
}

int bl_tlv_append_i16(struct bl_tlv_builder *builder, int16_t value)
{
    return bl_tlv_append_u16(builder, (uint16_t)value);
}

int bl_tlv_append_u32(struct bl_tlv_builder *builder, uint32_t value)
{
    if (!builder || builder->len + 4 > builder->cap)
    {
        return -1;
    }
    builder->buf[builder->len++] = (uint8_t)(value >> 24);
    builder->buf[builder->len++] = (uint8_t)(value >> 16);
    builder->buf[builder->len++] = (uint8_t)(value >> 8);
    builder->buf[builder->len++] = (uint8_t)value;
    return 0;
}

int bl_tlv_append_bytes(struct bl_tlv_builder *builder, const uint8_t *data, uint16_t len)
{
    if (!builder || (len && !data) || builder->len + len > builder->cap)
    {
        return -1;
    }
    if (len)
    {
        memcpy(builder->buf + builder->len, data, len);
        builder->len += len;
    }
    return 0;
}

static int bl_tlv_append_tlv_header(struct bl_tlv_builder *builder, uint8_t type, uint16_t len)
{
    if (bl_tlv_append_u8(builder, type))
    {
        return -1;
    }
    return bl_tlv_append_u16(builder, len);
}

int bl_tlv_append_tlv_u8(struct bl_tlv_builder *builder, uint8_t type, uint8_t value)
{
    if (bl_tlv_append_tlv_header(builder, type, 1))
    {
        return -1;
    }
    return bl_tlv_append_u8(builder, value);
}

int bl_tlv_append_tlv_u16(struct bl_tlv_builder *builder, uint8_t type, uint16_t value)
{
    if (bl_tlv_append_tlv_header(builder, type, 2))
    {
        return -1;
    }
    return bl_tlv_append_u16(builder, value);
}

int bl_tlv_append_tlv_i16(struct bl_tlv_builder *builder, uint8_t type, int16_t value)
{
    if (bl_tlv_append_tlv_header(builder, type, 2))
    {
        return -1;
    }
    return bl_tlv_append_i16(builder, value);
}

int bl_tlv_append_tlv_u32(struct bl_tlv_builder *builder, uint8_t type, uint32_t value)
{
    if (bl_tlv_append_tlv_header(builder, type, 4))
    {
        return -1;
    }
    return bl_tlv_append_u32(builder, value);
}

int bl_tlv_append_tlv_string(struct bl_tlv_builder *builder, uint8_t type, const char *value)
{
    uint16_t len = value ? (uint16_t)strlen(value) : 0;

    if (bl_tlv_append_tlv_header(builder, type, len))
    {
        return -1;
    }
    return bl_tlv_append_bytes(builder, (const uint8_t *)value, len);
}

int bl_tlv_append_tlv_block(struct bl_tlv_builder *builder, uint8_t type,
                            const uint8_t *value, uint16_t len)
{
    if (bl_tlv_append_tlv_header(builder, type, len))
    {
        return -1;
    }
    return bl_tlv_append_bytes(builder, value, len);
}

int bl_tlv_read_next(const uint8_t *data, uint16_t data_len, uint16_t *offset,
                     uint8_t *type, uint16_t *len, const uint8_t **value)
{
    uint16_t pos;
    uint16_t value_len;

    if (!data || !offset || !type || !len || !value)
    {
        return 0;
    }

    pos = *offset;
    if (pos + 3 > data_len)
    {
        return 0;
    }

    *type = data[pos++];
    value_len = bl_tlv_read_be16(&data[pos]);
    pos += 2;
    if (pos + value_len > data_len)
    {
        return 0;
    }

    *len = value_len;
    *value = &data[pos];
    *offset = (uint16_t)(pos + value_len);
    return 1;
}
