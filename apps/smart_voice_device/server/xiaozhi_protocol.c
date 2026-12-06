#include "xiaozhi_protocol.h"
#include "system/includes.h"
#include "json_c/json.h"

static enum xiaozhi_message_type parse_type(const char *value)
{
    if (!value) return XIAOZHI_MESSAGE_UNKNOWN;
    if (!strcmp(value, "hello")) return XIAOZHI_MESSAGE_HELLO;
    if (!strcmp(value, "tts")) return XIAOZHI_MESSAGE_TTS;
    if (!strcmp(value, "stt")) return XIAOZHI_MESSAGE_STT;
    if (!strcmp(value, "llm")) return XIAOZHI_MESSAGE_LLM;
    if (!strcmp(value, "listen")) return XIAOZHI_MESSAGE_LISTEN;
    return XIAOZHI_MESSAGE_UNKNOWN;
}

static enum xiaozhi_message_state parse_state(const char *value)
{
    if (!value) return XIAOZHI_MESSAGE_STATE_NONE;
    if (!strcmp(value, "start")) return XIAOZHI_MESSAGE_STATE_START;
    if (!strcmp(value, "sentence_start")) return XIAOZHI_MESSAGE_STATE_SENTENCE_START;
    if (!strcmp(value, "stop")) return XIAOZHI_MESSAGE_STATE_STOP;
    if (!strcmp(value, "detect")) return XIAOZHI_MESSAGE_STATE_DETECT;
    return XIAOZHI_MESSAGE_STATE_NONE;
}

const char *xiaozhi_message_state_name(enum xiaozhi_message_state state)
{
    switch (state) {
    case XIAOZHI_MESSAGE_STATE_START: return "start";
    case XIAOZHI_MESSAGE_STATE_SENTENCE_START: return "sentence_start";
    case XIAOZHI_MESSAGE_STATE_STOP: return "stop";
    case XIAOZHI_MESSAGE_STATE_DETECT: return "detect";
    default: return "";
    }
}

int xiaozhi_protocol_parse(const char *payload, size_t len,
                           struct xiaozhi_message *message)
{
    json_object *root;
    json_object *item;
    char *json_buf;
    const char *value;

    if (!payload || !len || !message) return -1;
    memset(message, 0, sizeof(*message));

    json_buf = zalloc(len + 1);
    if (!json_buf) return -1;
    memcpy(json_buf, payload, len);
    root = json_tokener_parse(json_buf);
    free(json_buf);
    if (!root) return -1;

    if (json_object_object_get_ex(root, "type", &item)) {
        message->type = parse_type(json_object_get_string(item));
    }
    if (json_object_object_get_ex(root, "state", &item)) {
        message->state = parse_state(json_object_get_string(item));
    }
    if (json_object_object_get_ex(root, "code", &item)) {
        message->has_code = 1;
        message->code = json_object_get_int(item);
    }
    if (json_object_object_get_ex(root, "version", &item)) {
        message->has_version = 1;
        message->version = json_object_get_int(item);
    }
    if (json_object_object_get_ex(root, "transport", &item)) {
        value = json_object_get_string(item);
        if (value) {
            snprintf(message->transport, sizeof(message->transport), "%s", value);
        }
    }
    if (json_object_object_get_ex(root, "session_id", &item)) {
        value = json_object_get_string(item);
        if (value) {
            snprintf(message->session_id, sizeof(message->session_id), "%s", value);
        }
    }
    if (json_object_object_get_ex(root, "text", &item)) {
        value = json_object_get_string(item);
        if (value) {
            snprintf(message->text, sizeof(message->text), "%s", value);
        }
    }

    json_object_put(root);
    return message->type == XIAOZHI_MESSAGE_UNKNOWN ? -1 : 0;
}
