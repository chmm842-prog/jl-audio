#ifndef WEBSOCKET_CONFIG_H
#define WEBSOCKET_CONFIG_H

struct websocket_config
{
    char url[192];
    char token[96];
    char firmware_version[32];
    char firmware_url[192];
    long long server_timestamp;
    int timezone_offset;
};

int websocket_config_fetch(struct websocket_config *result,
                           const char *device_id, const char *client_id);

#endif
