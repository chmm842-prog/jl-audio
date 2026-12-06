#ifndef SMART_VOICE_DEVICE_WIFI_CREDENTIALS_H
#define SMART_VOICE_DEVICE_WIFI_CREDENTIALS_H

#include "typedef.h"

#define WIFI_SSID_MAX_LEN 32
#define WIFI_PWD_MAX_LEN  63

int wifi_credentials_read(char *ssid, int ssid_len, char *pwd, int pwd_len);
int wifi_credentials_save(const char *ssid, u32 ssid_len, const char *pwd, u32 pwd_len);
int wifi_credentials_clear(void);

#endif
