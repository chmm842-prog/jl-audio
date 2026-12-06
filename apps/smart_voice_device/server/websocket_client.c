#include "websocket_client.h"
#include "websocket_config.h"
#include "xiaozhi_protocol.h"
#include "tts_player.h"
#include "voice_session.h"
#include "app_config.h"
#include "system/includes.h"
#include "os/os_api.h"
#include "wifi/wifi_connect.h"
#include "web_socket/websocket_api.h"
#include <stdarg.h>

#define ws_log_info(fmt, ...)  printf("[VOICE_WS] " fmt "\r\n", ## __VA_ARGS__)
#define ws_log_error(fmt, ...) printf("[VOICE_WS][err] " fmt "\r\n", ## __VA_ARGS__)

#ifndef CONFIG_VOICE_WS_RECONNECT_MS
#define CONFIG_VOICE_WS_RECONNECT_MS 5000
#endif
#ifndef CONFIG_VOICE_WS_RECV_TIMEOUT_MS
#define CONFIG_VOICE_WS_RECV_TIMEOUT_MS 10000
#endif
#ifndef CONFIG_VOICE_WS_TOKEN
#define CONFIG_VOICE_WS_TOKEN ""
#endif
#ifndef CONFIG_VOICE_WS_USER_AGENT
#define CONFIG_VOICE_WS_USER_AGENT "AC79N-Xiaozhi/1.0"
#endif

#define VOICE_WS_RECONNECT_MS    CONFIG_VOICE_WS_RECONNECT_MS
#define VOICE_WS_HELLO_BUF_SIZE  256
#define VOICE_WS_JSON_BUF_SIZE   160
#define VOICE_WS_TOKEN_SIZE      96
#define VOICE_WS_URL_SIZE        256
#define VOICE_WS_HOST_SIZE       96
#define VOICE_WS_PATH_SIZE       160
#define VOICE_WS_DEVICE_ID_SIZE  18
#define VOICE_WS_CLIENT_ID_SIZE  40
#define VOICE_WS_SESSION_ID_SIZE 64

enum voice_ws_session_state {
    VOICE_WS_SESSION_IDLE = 0,
    VOICE_WS_SESSION_HELLO_OK,
    VOICE_WS_SESSION_LISTENING,
    VOICE_WS_SESSION_TTS,
};

struct websocket_client_ctx {
    struct websocket_struct *ws;
    OS_MUTEX send_mutex;
    volatile u8 start_req;
    volatile u8 stop_req;
    volatile u8 running;
    volatile u8 connected;
    volatile u8 connecting;
    int pid;
    u32 last_retry_ms;
    char base_url[192];
    char url[VOICE_WS_URL_SIZE];
    char host[VOICE_WS_HOST_SIZE];
    char path[VOICE_WS_PATH_SIZE];
    char device_id[VOICE_WS_DEVICE_ID_SIZE];
    char client_id[VOICE_WS_CLIENT_ID_SIZE];
    char token[VOICE_WS_TOKEN_SIZE];
    char session_id[VOICE_WS_SESSION_ID_SIZE];
    char last_tts_state[24];
    enum voice_ws_session_state session_state;
    u16 port;
    u8 use_ssl;
};

static struct websocket_client_ctx voice_ws_ctx = {0};
#define __this (&voice_ws_ctx)
static u32 websocket_client_seq = 0;

static const char *voice_ws_state_name(enum voice_ws_session_state state)
{
    switch (state) {
    case VOICE_WS_SESSION_IDLE:
        return "idle";
    case VOICE_WS_SESSION_HELLO_OK:
        return "hello_ok";
    case VOICE_WS_SESSION_LISTENING:
        return "listening";
    case VOICE_WS_SESSION_TTS:
        return "tts";
    default:
        return "unknown";
    }
}

static void voice_ws_reset_session(void)
{
    __this->session_state = VOICE_WS_SESSION_IDLE;
    __this->session_id[0] = '\0';
    __this->last_tts_state[0] = '\0';
    tts_player_stop();
}

static void voice_ws_build_device_id(char *buf, u32 len)
{
    u8 mac[6] = {0};

    if (!buf || len < VOICE_WS_DEVICE_ID_SIZE) {
        return;
    }

    wifi_get_mac(mac);
    snprintf(buf, len, "%02X:%02X:%02X:%02X:%02X:%02X",
             mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
}

static void voice_ws_build_client_id(char *buf, u32 len)
{
    u8 mac[6] = {0};
    u8 uuid[16];
    u32 now = timer_get_ms();
    u32 seq = ++websocket_client_seq;

    if (!buf || len < VOICE_WS_CLIENT_ID_SIZE) {
        return;
    }

    wifi_get_mac(mac);
    uuid[0] = mac[0];
    uuid[1] = mac[1];
    uuid[2] = mac[2];
    uuid[3] = mac[3];
    uuid[4] = mac[4];
    uuid[5] = mac[5];
    uuid[6] = (now >> 24) & 0xff;
    uuid[7] = (now >> 16) & 0xff;
    uuid[8] = (now >> 8) & 0xff;
    uuid[9] = now & 0xff;
    uuid[10] = (seq >> 24) & 0xff;
    uuid[11] = (seq >> 16) & 0xff;
    uuid[12] = (seq >> 8) & 0xff;
    uuid[13] = seq & 0xff;
    uuid[14] = mac[0] ^ uuid[8] ^ uuid[10];
    uuid[15] = mac[5] ^ uuid[9] ^ uuid[13];

    uuid[6] = (uuid[6] & 0x0f) | 0x40;
    uuid[8] = (uuid[8] & 0x3f) | 0x80;

    snprintf(buf, len,
             "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
             uuid[0], uuid[1], uuid[2], uuid[3],
             uuid[4], uuid[5],
             uuid[6], uuid[7],
             uuid[8], uuid[9],
             uuid[10], uuid[11], uuid[12], uuid[13], uuid[14], uuid[15]);
}

static void voice_ws_prepare_identity(u8 renew_client_id)
{
    if (!__this->device_id[0]) {
        voice_ws_build_device_id(__this->device_id, sizeof(__this->device_id));
    }
    if (renew_client_id || !__this->client_id[0]) {
        voice_ws_build_client_id(__this->client_id, sizeof(__this->client_id));
    }
}

static int voice_ws_prepare_connect_url(void)
{
    const char *base_url = __this->base_url[0] ? __this->base_url : CONFIG_VOICE_WS_URL;
    const char *join = strchr(base_url, '?') ? "&" : "?";
    int len;

    voice_ws_prepare_identity(0);
    len = snprintf(__this->url, sizeof(__this->url),
                   "%s%sdevice-id=%s&client-id=%s",
                   base_url, join, __this->device_id, __this->client_id);
    if (len <= 0 || len >= sizeof(__this->url)) {
        __this->url[0] = '\0';
        ws_log_error("build ws url overflow");
        return -1;
    }
    return 0;
}

static int voice_ws_parse_url(const char *url)
{
    const char *prefix;
    const char *host_begin;
    const char *path_begin;
    const char *port_pos;
    char host_port[VOICE_WS_HOST_SIZE];
    u32 host_port_len;

    if (!url) {
        return -1;
    }

    if (!strncmp(url, "wss://", 6)) {
        __this->use_ssl = 1;
        prefix = url + 6;
        __this->port = 443;
    } else if (!strncmp(url, "ws://", 5)) {
        __this->use_ssl = 0;
        prefix = url + 5;
        __this->port = 80;
    } else {
        ws_log_error("unsupported ws url: %s", url);
        return -1;
    }

    host_begin = prefix;
    path_begin = strchr(host_begin, '/');
    if (!path_begin) {
        path_begin = host_begin + strlen(host_begin);
        snprintf(__this->path, sizeof(__this->path), "/");
    } else {
        snprintf(__this->path, sizeof(__this->path), "%s", path_begin);
    }

    host_port_len = path_begin - host_begin;
    if (!host_port_len || host_port_len >= sizeof(host_port)) {
        ws_log_error("invalid host in ws url: %s", url);
        return -1;
    }

    memcpy(host_port, host_begin, host_port_len);
    host_port[host_port_len] = '\0';

    port_pos = strrchr(host_port, ':');
    if (port_pos) {
        char *endptr = NULL;
        long port = strtol(port_pos + 1, &endptr, 10);
        if (!endptr || *endptr || port <= 0 || port > 65535) {
            ws_log_error("invalid port in ws url: %s", url);
            return -1;
        }
        __this->port = (u16)port;
        *((char *)port_pos) = '\0';
    }

    snprintf(__this->host, sizeof(__this->host), "%s", host_port);
    return 0;
}

static int voice_ws_build_hello(char *buf, u32 len)
{
    char mac_str[18];

    if (!buf || len < 64) {
        return -1;
    }

    voice_ws_prepare_identity(0);
    snprintf(mac_str, sizeof(mac_str), "%s", __this->device_id);

    return snprintf(buf, len,
                    "{\"type\":\"hello\",\"device_id\":\"%s\","
                    "\"device_name\":\"%s\",\"device_mac\":\"%s\","
                    "\"token\":\"%s\",\"audio_params\":{\"format\":\"opus\","
                    "\"sample_rate\":16000,\"channels\":1,"
                    "\"frame_duration\":60},\"features\":{\"mcp\":false}}",
                    __this->device_id,
                    CONFIG_VOICE_WS_DEVICE_NAME,
                    mac_str,
                    __this->token);
}

static void voice_ws_handle_text_frame(const char *payload, size_t len)
{
    struct xiaozhi_message message;

    if (xiaozhi_protocol_parse(payload, len, &message)) {
        ws_log_error("invalid protocol message");
        return;
    }

    if (message.session_id[0]) {
        snprintf(__this->session_id, sizeof(__this->session_id), "%s", message.session_id);
    }

    switch (message.type) {
    case XIAOZHI_MESSAGE_HELLO:
        if ((!message.has_code && __this->session_id[0]) || message.code == 0) {
            __this->session_state = VOICE_WS_SESSION_HELLO_OK;
        }
        ws_log_info("rx hello: code=%d session=%s", message.code, __this->session_id);
        break;
    case XIAOZHI_MESSAGE_TTS:
        snprintf(__this->last_tts_state, sizeof(__this->last_tts_state), "%s",
                 xiaozhi_message_state_name(message.state));
        if (message.state == XIAOZHI_MESSAGE_STATE_START) {
            __this->session_state = VOICE_WS_SESSION_TTS;
            tts_player_start();
            voice_session_on_server_response();
            voice_session_on_tts_start();
        } else if (message.state == XIAOZHI_MESSAGE_STATE_SENTENCE_START) {
            __this->session_state = VOICE_WS_SESSION_TTS;
        } else if (message.state == XIAOZHI_MESSAGE_STATE_STOP) {
            __this->session_state = __this->session_id[0] ? VOICE_WS_SESSION_HELLO_OK : VOICE_WS_SESSION_IDLE;
            /* Drain queued TTS audio; tts_player.c provides a forced-stop timeout. */
            tts_player_finish();
        }
        ws_log_info("rx tts: state=%d text=%s", message.state, message.text[0] ? message.text : "-");
        break;
    case XIAOZHI_MESSAGE_STT:
        ws_log_info("rx stt: %s", message.text[0] ? message.text : "-");
        break;
    case XIAOZHI_MESSAGE_LLM:
        ws_log_info("rx llm: %s", message.text[0] ? message.text : "-");
        break;
    case XIAOZHI_MESSAGE_LISTEN:
        if (message.state == XIAOZHI_MESSAGE_STATE_START || message.state == XIAOZHI_MESSAGE_STATE_DETECT) {
            __this->session_state = VOICE_WS_SESSION_LISTENING;
        } else if (message.state == XIAOZHI_MESSAGE_STATE_STOP) {
            __this->session_state = __this->session_id[0] ? VOICE_WS_SESSION_HELLO_OK : VOICE_WS_SESSION_IDLE;
        }
        ws_log_info("rx listen: state=%d text=%s", message.state, message.text[0] ? message.text : "-");
        break;
    default:
        break;
    }
}
static void voice_ws_on_binary_frame(const void *payload, u32 len)
{
    if (tts_player_push_opus(payload, len)) {
        ws_log_error("downlink push fail: %u bytes", len);
    }
}

static void voice_ws_recv_cb(u8 *buf, u32 len, u8 type, void *priv)
{
    u8 opcode = type & 0x0f;
    (void)priv;

    if (!buf || !len) {
        return;
    }

    if (opcode == WCT_TXTDATA) {
        ws_log_info("rx text: %.*s", (int)len, (const char *)buf);
        voice_ws_handle_text_frame((const char *)buf, len);
        return;
    }

    if (opcode == WCT_BINDATA) {
        voice_ws_on_binary_frame(buf, len);
        return;
    }

    if (opcode == WCT_DISCONN) {
        ws_log_info("rx close frame");
        __this->connected = 0;
        return;
    }

    if (opcode == WCT_PING || opcode == WCT_PONG) {
        ws_log_info("rx ws ctrl: type=0x%x len=%u", type, len);
        return;
    }

    ws_log_info("rx ws frame: type=0x%x len=%u", type, len);
}

static void voice_ws_ws_reg(struct websocket_struct *ws, char mode)
{
    memset(ws, 0, sizeof(*ws));
    ws->_init = websockets_client_socket_init;
    ws->_exit = websockets_client_socket_exit;
    ws->_handshack = webcockets_client_socket_handshack;
    ws->_send = websockets_client_socket_send;
    ws->_recv_thread = websockets_client_socket_recv_thread;
    ws->_heart_thread = websockets_client_socket_heart_thread;
    ws->_recv_cb = voice_ws_recv_cb;
    ws->_recv = NULL;
    ws->websocket_mode = mode;
    ws->priv = __this;
}

static int voice_ws_ws_init(struct websocket_struct *ws)
{
    int err;

    ws->ip_or_url = (u8 *)__this->url;
    ws->origin_str = NULL;
    /* Restore the handshake parameters used by the previously working client. */
    ws->user_agent_str = NULL;
    ws->recv_time_out = 1000;

    ws_log_info("handshake mode: legacy-compatible, user-agent off, timeout=1000");

    err = websockets_struct_check(sizeof(struct websocket_struct));
    if (err == FALSE) {
        ws_log_error("websocket struct mismatch");
        return -1;
    }
    if (ws->_init(ws) == FALSE) {
        ws_log_error("ws init fail");
        return -1;
    }
    return 0;
}

static int voice_ws_send_packet(const void *data, u32 len, u8 type)
{
    int err;

    if (!__this->connected || !__this->ws || !data || !len) {
        return -1;
    }

    os_mutex_pend(&__this->send_mutex, 0);
    err = __this->ws->_send(__this->ws, (u8 *)data, len, type);
    os_mutex_post(&__this->send_mutex);

    if (err == FALSE) {
        ws_log_error("tx %s fail: %u bytes",
                     type == WCT_BINDATA ? "binary" : "text", len);
        __this->connected = 0;
        return -1;
    }

    if (type != WCT_BINDATA) {
        ws_log_info("tx text: %u bytes", len);
    }
    return 0;
}

static int voice_ws_send_hello(void)
{
    char hello[VOICE_WS_HELLO_BUF_SIZE];
    int len = voice_ws_build_hello(hello, sizeof(hello));

    if (len <= 0 || len >= sizeof(hello)) {
        ws_log_error("build hello fail");
        return -1;
    }

    ws_log_info("queue hello: device_id=%s token=%s",
                __this->device_id, __this->token[0] ? "set" : "empty");
    return voice_ws_send_packet(hello, len, WCT_TXTDATA);
}

static int voice_ws_send_jsonf(const char *fmt, ...)
{
    char buf[VOICE_WS_JSON_BUF_SIZE];
    va_list ap;
    int len;

    if (!fmt) {
        return -1;
    }

    va_start(ap, fmt);
    len = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);

    if (len <= 0 || len >= sizeof(buf)) {
        ws_log_error("json format overflow");
        return -1;
    }

    return voice_ws_send_packet(buf, len, WCT_TXTDATA);
}

static void voice_ws_set_endpoint(const char *url, const char *token)
{
    if (url && url[0]) {
        snprintf(__this->base_url, sizeof(__this->base_url), "%s", url);
    } else {
        __this->base_url[0] = '\0';
    }
    __this->url[0] = '\0';

    if (token && token[0]) {
        snprintf(__this->token, sizeof(__this->token), "%s", token);
    } else {
        __this->token[0] = '\0';
    }
}

static int voice_ws_refresh_endpoint(void)
{
    struct websocket_config result;

    voice_ws_prepare_identity(1);
    if (!websocket_config_fetch(&result, __this->device_id, __this->client_id) && result.url[0]) {
        voice_ws_set_endpoint(result.url, result.token);
        if (!voice_ws_prepare_connect_url()) {
            ws_log_info("use ota ws url: %s", __this->base_url);
        }
        return 0;
    }

    voice_ws_set_endpoint(CONFIG_VOICE_WS_URL, CONFIG_VOICE_WS_TOKEN);
    voice_ws_prepare_connect_url();
    ws_log_error("ota query fail, fallback to config ws url");
    return -1;
}

static void voice_ws_ws_close(void)
{
    struct websocket_struct *ws = __this->ws;

    __this->connected = 0;
    __this->connecting = 0;
    voice_ws_reset_session();

    if (!ws) {
        return;
    }

    if (ws->ping_thread_id) {
        thread_kill(&ws->ping_thread_id, KILL_WAIT);
        ws->ping_thread_id = 0;
    }
    if (ws->recv_thread_id) {
        thread_kill(&ws->recv_thread_id, KILL_WAIT);
        ws->recv_thread_id = 0;
    }

    ws->_exit(ws);
    free(ws);
    __this->ws = NULL;
    ws_log_info("ws closed");
}

static int voice_ws_connect(void)
{
    struct websocket_struct *ws;
    char mode;

    if (__this->connecting || __this->connected) {
        return 0;
    }
    if (voice_ws_prepare_connect_url()) {
        return -1;
    }
    if (voice_ws_parse_url(__this->url)) {
        return -1;
    }

    ws_log_info("connect start: addr=%s host=%s port=%u path=%s ssl=%d",
                __this->host, __this->host, __this->port, __this->path, __this->use_ssl);
    ws = zalloc(sizeof(*ws));
    if (!ws) {
        ws_log_error("alloc websocket info fail");
        return -1;
    }

    mode = __this->use_ssl ? WEBSOCKETS_MODE : WEBSOCKET_MODE;
    voice_ws_ws_reg(ws, mode);
    __this->connecting = 1;

    if (voice_ws_ws_init(ws)) {
        free(ws);
        __this->connecting = 0;
        return -1;
    }
    if (ws->_handshack(ws) == FALSE) {
        ws_log_error("ws handshake fail");
        ws->_exit(ws);
        free(ws);
        __this->connecting = 0;
        return -1;
    }

    thread_fork("voice_ws_heart", 19, 512, 0, &ws->ping_thread_id, ws->_heart_thread, ws);
    /*
     * 下行 TTS 二进制帧当前直接在 recv 线程内做 Opus 解码。
     * 4096 栈在 silk_Decode 路径上仍然可能不够，先提高到 12KB，
     * 把“解码内部栈写穿”和“外层 PCM 缓冲问题”明确分开。
     */
    thread_fork("voice_ws_recv", 18, 12288, 0, &ws->recv_thread_id, ws->_recv_thread, ws);

    __this->ws = ws;
    __this->connecting = 0;
    __this->connected = 1;
    voice_ws_reset_session();
    ws_log_info("ws established");
    voice_ws_send_hello();
    return 0;
}

static void websocket_client_task(void *priv)
{
    (void)priv;
    os_mutex_create(&__this->send_mutex);
    __this->running = 1;
    __this->connected = 0;
    __this->connecting = 0;
    __this->stop_req = 0;
    __this->last_retry_ms = 0;
    voice_ws_reset_session();
    voice_ws_refresh_endpoint();

    ws_log_info("task start");
    while (!__this->stop_req) {
        if (__this->connected && __this->ws &&
            __this->ws->websocket_valid != ESTABLISHED) {
            ws_log_error("websocket invalid: %u", __this->ws->websocket_valid);
            voice_ws_ws_close();
        }

        if (!__this->connected && !__this->connecting) {
            u32 now = timer_get_ms();
            if (__this->last_retry_ms == 0 || (now - __this->last_retry_ms) >= VOICE_WS_RECONNECT_MS) {
                __this->last_retry_ms = now;
                voice_ws_connect();
            }
        }
        os_time_dly(1);
    }

    ws_log_info("task stop");
    voice_ws_ws_close();
    __this->running = 0;
    __this->pid = 0;
    __this->stop_req = 0;
    os_mutex_del(&__this->send_mutex, OS_DEL_ALWAYS);
}

int websocket_client_start(void)
{
#if !CONFIG_VOICE_WS_CLIENT_ENABLE
    return 0;
#else
    if (__this->running || __this->pid) {
        ws_log_info("already running");
        return 0;
    }

    __this->start_req = 1;
    if (thread_fork(CONFIG_VOICE_WS_TASK_NAME, 8, 4096, 0, &__this->pid, websocket_client_task, NULL) != OS_NO_ERR) {
        __this->start_req = 0;
        __this->pid = 0;
        ws_log_error("thread_fork fail");
        return -1;
    }

    ws_log_info("start requested");
    return 0;
#endif
}

void websocket_client_stop(void)
{
#if CONFIG_VOICE_WS_CLIENT_ENABLE
    if (!__this->running && !__this->pid) {
        return;
    }

    __this->stop_req = 1;
    ws_log_info("stop requested");
#endif
}

int websocket_client_send_text(const char *text)
{
#if !CONFIG_VOICE_WS_CLIENT_ENABLE
    return -1;
#else
    if (!text) {
        return -1;
    }
    return voice_ws_send_packet(text, strlen(text), WCT_TXTDATA);
#endif
}

int websocket_client_send_binary(const void *data, unsigned int len)
{
#if !CONFIG_VOICE_WS_CLIENT_ENABLE
    return -1;
#else
    if (!data || !len) {
        return -1;
    }
    return voice_ws_send_packet(data, len, WCT_BINDATA);
#endif
}

int websocket_client_send_listen_start(void)
{
#if !CONFIG_VOICE_WS_CLIENT_ENABLE
    return -1;
#else
    int err;
    if (__this->session_id[0]) {
        err = voice_ws_send_jsonf("{\"type\":\"listen\",\"state\":\"start\",\"session_id\":\"%s\"}",
                                  __this->session_id);
    } else {
        err = voice_ws_send_jsonf("{\"type\":\"listen\",\"state\":\"start\"}");
    }
    if (!err) {
        __this->session_state = VOICE_WS_SESSION_LISTENING;
    }
    return err;
#endif
}

int websocket_client_send_listen_stop(int manual)
{
#if !CONFIG_VOICE_WS_CLIENT_ENABLE
    return -1;
#else
    int err;
    if (manual) {
        if (__this->session_id[0]) {
            err = voice_ws_send_jsonf("{\"type\":\"listen\",\"state\":\"stop\",\"mode\":\"manual\",\"session_id\":\"%s\"}",
                                      __this->session_id);
        } else {
            err = voice_ws_send_jsonf("{\"type\":\"listen\",\"state\":\"stop\",\"mode\":\"manual\"}");
        }
    } else {
        if (__this->session_id[0]) {
            err = voice_ws_send_jsonf("{\"type\":\"listen\",\"state\":\"stop\",\"session_id\":\"%s\"}",
                                      __this->session_id);
        } else {
            err = voice_ws_send_jsonf("{\"type\":\"listen\",\"state\":\"stop\"}");
        }
    }
    if (!err) {
        __this->session_state = __this->session_id[0] ? VOICE_WS_SESSION_HELLO_OK : VOICE_WS_SESSION_IDLE;
    }
    return err;
#endif
}

int websocket_client_send_abort(void)
{
#if !CONFIG_VOICE_WS_CLIENT_ENABLE
    return -1;
#else
    if (__this->session_id[0]) {
        return voice_ws_send_jsonf("{\"type\":\"abort\",\"session_id\":\"%s\"}",
                                   __this->session_id);
    }
    return voice_ws_send_jsonf("{\"type\":\"abort\"}");
#endif
}

int websocket_client_is_running(void)
{
    return __this->running;
}

int websocket_client_is_ready(void)
{
    return __this->running && __this->connected && __this->session_id[0];
}

void websocket_client_dump_info(void)
{
    ws_log_info("enable: %d", CONFIG_VOICE_WS_CLIENT_ENABLE);
    ws_log_info("config url: %s", CONFIG_VOICE_WS_URL);
    ws_log_info("base url: %s", __this->base_url[0] ? __this->base_url : "(unset)");
    ws_log_info("active url: %s", __this->url[0] ? __this->url : "(unset)");
    ws_log_info("connect ip override: %s",
                CONFIG_VOICE_WS_CONNECT_IP_OVERRIDE[0] ? CONFIG_VOICE_WS_CONNECT_IP_OVERRIDE : "(off)");
    ws_log_info("device_id: %s", __this->device_id[0] ? __this->device_id : "(unset)");
    ws_log_info("client_id: %s", __this->client_id[0] ? __this->client_id : "(unset)");
    ws_log_info("token: %s", __this->token[0] ? "(set)" : "(empty)");
    ws_log_info("running: %d, connected: %d, connecting: %d",
                __this->running, __this->connected, __this->connecting);
    ws_log_info("session_state: %s, session_id: %s, last_tts: %s",
                voice_ws_state_name(__this->session_state),
                __this->session_id[0] ? __this->session_id : "-",
                __this->last_tts_state[0] ? __this->last_tts_state : "-");
}
