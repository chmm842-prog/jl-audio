#include "websocket_config.h"
#include "app_config.h"
#include "system/includes.h"
#include "os/os_api.h"
#include "wifi/wifi_connect.h"
#include "http/http_cli.h"
#include "json_c/json.h"

#define config_log_info(fmt, ...)  printf("[WEBSOCKET_CONFIG] " fmt "\r\n", ## __VA_ARGS__)
#define config_log_error(fmt, ...) printf("[WEBSOCKET_CONFIG][err] " fmt "\r\n", ## __VA_ARGS__)

#define WEBSOCKET_CONFIG_REQ_BODY_SIZE     192
#define WEBSOCKET_CONFIG_REQ_HEADER_SIZE   512
#define WEBSOCKET_CONFIG_RESP_BUF_SIZE     2048
#define WEBSOCKET_CONFIG_URL_SIZE          256
#define WEBSOCKET_CONFIG_PREVIEW_LEN       160

#ifndef CONFIG_WEBSOCKET_CONFIG_ENABLE
#define CONFIG_WEBSOCKET_CONFIG_ENABLE 1
#endif

static int websocket_config_parse_url(const char *url,
                                      char *host,
                                      size_t host_len,
                                      char *path,
                                      size_t path_len)
{
    const char *host_begin;
    const char *path_begin;
    size_t copy_len;

    if (!url || !url[0] || !host || !host_len || !path || !path_len) {
        return -1;
    }

    host_begin = strstr(url, "://");
    host_begin = host_begin ? host_begin + 3 : url;
    path_begin = strchr(host_begin, '/');
    if (!path_begin) {
        if (snprintf(host, host_len, "%s", host_begin) >= host_len) {
            return -1;
        }
        snprintf(path, path_len, "/");
        return 0;
    }

    copy_len = path_begin - host_begin;
    if (!copy_len || copy_len >= host_len) {
        return -1;
    }

    memcpy(host, host_begin, copy_len);
    host[copy_len] = '\0';
    if (snprintf(path, path_len, "%s", path_begin) >= path_len) {
        return -1;
    }
    return 0;
}

static int websocket_config_parse_response(const char *payload,
                                           struct websocket_config *result)
{
    json_object *root = NULL;
    json_object *item = NULL;
    json_object *sub = NULL;

    if (!payload || !result) {
        return -1;
    }

    root = json_tokener_parse(payload);
    if (!root) {
        config_log_error("json parse fail, preview=%.160s", payload);
        return -1;
    }

    if (json_object_object_get_ex(root, "server_time", &sub)) {
        if (json_object_object_get_ex(sub, "timestamp", &item)) {
            result->server_timestamp = json_object_get_int64(item);
        }
        if (json_object_object_get_ex(sub, "timezone_offset", &item)) {
            result->timezone_offset = json_object_get_int(item);
        }
    }

    if (json_object_object_get_ex(root, "firmware", &sub)) {
        if (json_object_object_get_ex(sub, "version", &item)) {
            snprintf(result->firmware_version, sizeof(result->firmware_version), "%s",
                     json_object_get_string(item));
        }
        if (json_object_object_get_ex(sub, "url", &item)) {
            snprintf(result->firmware_url, sizeof(result->firmware_url), "%s",
                     json_object_get_string(item));
        }
    }

    if (json_object_object_get_ex(root, "websocket", &sub)) {
        if (json_object_object_get_ex(sub, "url", &item)) {
            snprintf(result->url, sizeof(result->url), "%s",
                     json_object_get_string(item));
        }
        if (json_object_object_get_ex(sub, "token", &item)) {
            snprintf(result->token, sizeof(result->token), "%s",
                     json_object_get_string(item));
        }
    }

    json_object_put(root);
    return result->url[0] ? 0 : -1;
}

static void websocket_config_dump_result(const struct websocket_config *result)
{
    if (!result) {
        return;
    }

    config_log_info("ws_url: %s", result->url[0] ? result->url : "-");
    config_log_info("token: %s", result->token[0] ? "(set)" : "(empty)");
    config_log_info("fw_ver: %s fw_url: %s",
                    result->firmware_version[0] ? result->firmware_version : "-",
                    result->firmware_url[0] ? result->firmware_url : "-");
}

static int websocket_config_make_url_variant(const char *configured_url,
                                             unsigned int attempt,
                                             char *out,
                                             size_t out_len)
{
    size_t len;

    if (!configured_url || !configured_url[0] || !out || out_len < 2) {
        return -1;
    }

    len = strlen(configured_url);
    if (attempt == 0) {
        if (len >= out_len) {
            return -1;
        }
        memcpy(out, configured_url, len + 1);
        return 0;
    }

    /*
     * Some reverse proxies register /xiaozhi/ota and others register
     * /xiaozhi/ota/. Retry the opposite form after a 404/HTTP failure.
     */
    if (configured_url[len - 1] == '/') {
        if (len - 1 >= out_len) {
            return -1;
        }
        memcpy(out, configured_url, len - 1);
        out[len - 1] = '\0';
    } else {
        if (len + 1 >= out_len) {
            return -1;
        }
        memcpy(out, configured_url, len);
        out[len] = '/';
        out[len + 1] = '\0';
    }
    return 0;
}

static int websocket_config_fetch_once(struct websocket_config *result,
                                       const char *device_id,
                                       const char *client_id,
                                       const char *request_url)
{
    char host[96];
    char path[128];
    char body[WEBSOCKET_CONFIG_REQ_BODY_SIZE];
    char *header = NULL;
    char *resp_buf = NULL;
    http_body_obj recv_body = {0};
    httpcli_ctx ctx = {0};
    int body_len;
    int header_len;
    int ret = -1;

    if (websocket_config_parse_url(request_url, host, sizeof(host), path, sizeof(path))) {
        config_log_error("parse config url fail: %s", request_url);
        return -1;
    }

    header = zalloc(WEBSOCKET_CONFIG_REQ_HEADER_SIZE);
    resp_buf = zalloc(WEBSOCKET_CONFIG_RESP_BUF_SIZE);
    if (!header || !resp_buf) {
        config_log_error("alloc request buffer fail");
        goto __out;
    }

    body_len = snprintf(body, sizeof(body),
                        "{\"board\":{\"type\":\"%s\"},"
                        "\"application\":{\"version\":\"%s\"}}",
                        CONFIG_WEBSOCKET_CONFIG_BOARD_TYPE,
                        CONFIG_WEBSOCKET_CONFIG_APP_VERSION);
    if (body_len <= 0 || body_len >= sizeof(body)) {
        config_log_error("request body overflow");
        goto __out;
    }

    header_len = snprintf(header, WEBSOCKET_CONFIG_REQ_HEADER_SIZE,
                          "POST %s HTTP/1.1\r\n"
                          "Host: %s\r\n"
                          "Accept: application/json\r\n"
                          "Content-Type: application/json\r\n"
                          "Content-Length: %u\r\n"
                          "Connection: close\r\n"
                          "device-id: %s\r\n"
                          "client-id: %s\r\n"
                          "device-model: %s\r\n"
                          "device-version: %s\r\n\r\n",
                          path,
                          host,
                          (u32)body_len,
                          device_id,
                          client_id,
                          CONFIG_WEBSOCKET_CONFIG_BOARD_TYPE,
                          CONFIG_WEBSOCKET_CONFIG_APP_VERSION);
    if (header_len <= 0 || header_len >= WEBSOCKET_CONFIG_REQ_HEADER_SIZE) {
        config_log_error("request header overflow");
        goto __out;
    }

    recv_body.p = resp_buf;
    recv_body.buf_len = WEBSOCKET_CONFIG_RESP_BUF_SIZE - 1;
    recv_body.buf_count = 1;
    recv_body.recv_len = 0;

    ctx.url = request_url;
    ctx.user_http_header = header;
    ctx.post_data = body;
    ctx.data_len = body_len;
    ctx.timeout_millsec = CONFIG_WEBSOCKET_CONFIG_TIMEOUT_MS;
    ctx.connection = "close";
    ctx.priv = &recv_body;

    config_log_info("query: %s", request_url);
    config_log_info("request: host=%s path=%s timeout=%d",
                    host, path, ctx.timeout_millsec);
    config_log_info("identity: device_id=%s client_id=%s",
                    device_id, client_id);

    ret = httpcli_post(&ctx);
    if (recv_body.recv_len >= WEBSOCKET_CONFIG_RESP_BUF_SIZE) {
        recv_body.recv_len = WEBSOCKET_CONFIG_RESP_BUF_SIZE - 1;
    }
    resp_buf[recv_body.recv_len] = '\0';

    if (ret != HERROR_OK) {
        config_log_error("httpcli_post fail: %d, recv_len=%u",
                         ret, recv_body.recv_len);
        if (recv_body.recv_len) {
            config_log_error("partial response: %.*s",
                             (int)((recv_body.recv_len > WEBSOCKET_CONFIG_PREVIEW_LEN) ?
                                   WEBSOCKET_CONFIG_PREVIEW_LEN : recv_body.recv_len),
                             resp_buf);
        }
        ret = -1;
        goto __out;
    }

    if (!recv_body.recv_len) {
        config_log_error("empty response");
        ret = -1;
        goto __out;
    }

    config_log_info("response: %u bytes", recv_body.recv_len);
    ret = websocket_config_parse_response(resp_buf, result);
    if (ret) {
        config_log_error("parse response fail");
        goto __out;
    }

    websocket_config_dump_result(result);

__out:
    httpcli_close(&ctx);
    if (header) {
        free(header);
    }
    if (resp_buf) {
        free(resp_buf);
    }
    return ret;
}

int websocket_config_fetch(struct websocket_config *result,
                           const char *device_id,
                           const char *client_id)
{
#if !CONFIG_WEBSOCKET_CONFIG_ENABLE
    (void)result;
    (void)device_id;
    (void)client_id;
    config_log_info("ota config query disabled");
    return -1;
#else
    char request_url[WEBSOCKET_CONFIG_URL_SIZE];
    unsigned int attempt;

    if (!result || !device_id || !device_id[0] || !client_id || !client_id[0]) {
        return -1;
    }

    memset(result, 0, sizeof(*result));

    for (attempt = 0; attempt < 2; ++attempt) {
        if (websocket_config_make_url_variant(CONFIG_WEBSOCKET_CONFIG_URL,
                                              attempt,
                                              request_url,
                                              sizeof(request_url))) {
            break;
        }

        memset(result, 0, sizeof(*result));
        if (!websocket_config_fetch_once(result, device_id, client_id, request_url)) {
            return 0;
        }
    }

    config_log_error("all ota config url variants failed");
    return -1;
#endif
}
