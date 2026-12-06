#ifndef SMART_VOICE_DEVICE_WIFI_MANAGER_H
#define SMART_VOICE_DEVICE_WIFI_MANAGER_H

#include "typedef.h"

struct wifi_scan_ssid_info;

void wifi_and_network_on(void);
void wifi_and_network_off(void);
void wifi_return_sta_mode(void);
void wifi_sta_connect_len(char *ssid, u8 ssid_len, char *pwd, u8 pwd_len, char save);
void wifi_sta_connect(char *ssid, char *pwd, char save);
int get_wifi_scan_ssid_info(struct wifi_scan_ssid_info **ssid_info);

#endif
