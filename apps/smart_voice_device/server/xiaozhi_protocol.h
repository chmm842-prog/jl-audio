#ifndef XIAOZHI_PROTOCOL_H
#define XIAOZHI_PROTOCOL_H

#include <stddef.h>

#define XIAOZHI_MESSAGE_SESSION_ID_SIZE 64
#define XIAOZHI_MESSAGE_TEXT_SIZE       160
#define XIAOZHI_MESSAGE_TRANSPORT_SIZE  16

enum xiaozhi_message_type {
    XIAOZHI_MESSAGE_UNKNOWN = 0,
    XIAOZHI_MESSAGE_HELLO,
    XIAOZHI_MESSAGE_TTS,
    XIAOZHI_MESSAGE_STT,
    XIAOZHI_MESSAGE_LLM,
    XIAOZHI_MESSAGE_LISTEN,
};

enum xiaozhi_message_state {
    XIAOZHI_MESSAGE_STATE_NONE = 0,
    XIAOZHI_MESSAGE_STATE_START,
    XIAOZHI_MESSAGE_STATE_SENTENCE_START,
    XIAOZHI_MESSAGE_STATE_STOP,
    XIAOZHI_MESSAGE_STATE_DETECT,
};

struct xiaozhi_message {
    enum xiaozhi_message_type type;
    enum xiaozhi_message_state state;
    int has_code;
    int code;
    int has_version;
    int version;
    char transport[XIAOZHI_MESSAGE_TRANSPORT_SIZE];
    char session_id[XIAOZHI_MESSAGE_SESSION_ID_SIZE];
    char text[XIAOZHI_MESSAGE_TEXT_SIZE];
};

int xiaozhi_protocol_parse(const char *payload, size_t len,
                           struct xiaozhi_message *message);
const char *xiaozhi_message_state_name(enum xiaozhi_message_state state);

#endif
