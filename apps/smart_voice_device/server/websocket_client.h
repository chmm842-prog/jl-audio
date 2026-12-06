#ifndef WEBSOCKET_CLIENT_H
#define WEBSOCKET_CLIENT_H

int websocket_client_start(void);
void websocket_client_stop(void);
int websocket_client_send_text(const char *text);
int websocket_client_send_binary(const void *data, unsigned int len);
int websocket_client_send_listen_start(void);
int websocket_client_send_listen_stop(int manual);
int websocket_client_send_abort(void);
int websocket_client_is_running(void);
int websocket_client_is_ready(void);
void websocket_client_dump_info(void);

#endif
