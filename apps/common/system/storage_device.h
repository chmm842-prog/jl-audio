#ifndef STORAGE_DEVICE_H
#define STORAGE_DEVICE_H

/* Storage mount-state and formatting interfaces implemented by device_mount.c. */
int storage_device_ready(void);

int sdcard_storage_device_ready(const char *sd_name);
int sdcard_storage_device_format(const char *sd_name);

int udisk_storage_device_ready(int id);
int udisk_storage_device_format(int id);

#endif
