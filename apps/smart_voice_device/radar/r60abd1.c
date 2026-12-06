#include "system/includes.h"
#include "app_config.h"
#include "r60abd1.h"
#include "uart.h"
#include <string.h>

#ifndef CONFIG_RADAR_R60ABD1_ENABLE
#define CONFIG_RADAR_R60ABD1_ENABLE 0
#endif

#ifndef CONFIG_RADAR_R60ABD1_UART_NAME
#define CONFIG_RADAR_R60ABD1_UART_NAME "uart1"
#endif

#ifndef CONFIG_RADAR_R60ABD1_UART_RX_BUF_SIZE
#define CONFIG_RADAR_R60ABD1_UART_RX_BUF_SIZE 512
#endif

#define R60_FRAME_HEADER1 0x53
#define R60_FRAME_HEADER2 0x59
#define R60_FRAME_TAIL1   0x54
#define R60_FRAME_TAIL2   0x43

#define R60_CTRL_PRESENCE 0x80
#define R60_CTRL_BREATH   0x81
#define R60_CTRL_SLEEP    0x84
#define R60_CTRL_HEART    0x85

#define R60_PARSE_BUF_SIZE 128

static OS_MUTEX radar_mutex;
static u8 radar_mutex_ready;
static struct radar_r60abd1_data radar_data;
static u8 parse_buf[R60_PARSE_BUF_SIZE];
static u16 parse_len;
static void *radar_uart_hdl;
static u32 radar_rx_bytes;
static u32 radar_frame_count;
static u32 radar_checksum_errors;
static u32 radar_last_rx_log_ms;
static u32 radar_last_frame_log_ms;

#if CONFIG_RADAR_R60ABD1_ENABLE
static int radar_uart_pid;
static u8 radar_uart_cbuf[CONFIG_RADAR_R60ABD1_UART_RX_BUF_SIZE] __attribute__((aligned(32)));
#endif

extern u32 timer_get_ms(void);

static void radar_lock_init(void)
{
    if (!radar_mutex_ready) {
        os_mutex_create(&radar_mutex);
        radar_mutex_ready = 1;
    }
}

static s16 r60_parse_signed_coordinate(u16 raw_value)
{
    s16 value = (s16)(raw_value & 0x7fff);

    if (raw_value & 0x8000) {
        value = -value;
    }
    return value;
}

static void r60_update_timestamp(void)
{
    radar_data.update_ms = timer_get_ms();
}

static int r60_parse_frame(const u8 *frame, u16 frame_len)
{
    u8 checksum = 0;
    u8 ctrl;
    u8 cmd;
    u16 data_len;

    if (!frame || frame_len < 9) {
        return -1;
    }
    if (frame[0] != R60_FRAME_HEADER1 || frame[1] != R60_FRAME_HEADER2 ||
        frame[frame_len - 2] != R60_FRAME_TAIL1 ||
        frame[frame_len - 1] != R60_FRAME_TAIL2) {
        return -1;
    }

    data_len = ((u16)frame[4] << 8) | frame[5];
    if ((u16)(9 + data_len) != frame_len) {
        return -1;
    }

    for (u16 i = 0; i < frame_len - 3; i++) {
        checksum += frame[i];
    }
    if (checksum != frame[frame_len - 3]) {
        radar_checksum_errors++;
        printf("[R60] checksum error, expect=%02x actual=%02x\n", checksum, frame[frame_len - 3]);
        return -1;
    }

    ctrl = frame[2];
    cmd = frame[3];

    radar_lock_init();
    os_mutex_pend(&radar_mutex, 0);

    switch (ctrl) {
    case R60_CTRL_PRESENCE:
        switch (cmd) {
        case 0x01:
            if (data_len >= 1) {
                radar_data.presence = frame[6];
            }
            break;
        case 0x02:
            if (data_len >= 1) {
                radar_data.motion = frame[6];
            }
            break;
        case 0x03:
            if (data_len >= 1) {
                radar_data.body_movement = frame[6];
            }
            break;
        case 0x04:
            if (data_len >= 2) {
                radar_data.distance_cm = ((u16)frame[6] << 8) | frame[7];
            }
            break;
        case 0x05:
            if (data_len >= 6) {
                radar_data.pos_x_mm = r60_parse_signed_coordinate(((u16)frame[6] << 8) | frame[7]);
                radar_data.pos_y_mm = r60_parse_signed_coordinate(((u16)frame[8] << 8) | frame[9]);
                radar_data.pos_z_mm = r60_parse_signed_coordinate(((u16)frame[10] << 8) | frame[11]);
            }
            break;
        default:
            break;
        }
        break;

    case R60_CTRL_BREATH:
        switch (cmd) {
        case 0x02:
            if (data_len >= 1) {
                radar_data.breath_rate_x10 = (u16)frame[6] * 10;
            }
            break;
        case 0x05:
            if (data_len >= 1) {
                radar_data.breath_waveform = frame[6];
            }
            break;
        default:
            break;
        }
        break;

    case R60_CTRL_HEART:
        switch (cmd) {
        case 0x02:
            if (data_len >= 1) {
                radar_data.heart_rate_x10 = (u16)frame[6] * 10;
            }
            break;
        case 0x05:
            if (data_len >= 1) {
                radar_data.heart_waveform = frame[6];
            }
            break;
        default:
            break;
        }
        break;

    case R60_CTRL_SLEEP:
        switch (cmd) {
        case 0x0c:
        case 0x8d:
            if (data_len >= 2) {
                radar_data.presence = frame[6];
                radar_data.sleep_state = frame[7];
            }
            break;
        default:
            break;
        }
        break;

    default:
        break;
    }

    r60_update_timestamp();
    radar_frame_count++;
    radar_data.rx_bytes = radar_rx_bytes;
    radar_data.frame_count = radar_frame_count;
    radar_data.checksum_errors = radar_checksum_errors;

    if (radar_data.update_ms - radar_last_frame_log_ms >= 5000) {
        radar_last_frame_log_ms = radar_data.update_ms;
        printf("[R60] frame=%u ctrl=%02x cmd=%02x presence=%u motion=%u dist=%u hr=%u br=%u wave=%u/%u\n",
               radar_frame_count, ctrl, cmd, radar_data.presence, radar_data.motion,
               radar_data.distance_cm, radar_data.heart_rate_x10, radar_data.breath_rate_x10,
               radar_data.heart_waveform, radar_data.breath_waveform);
    }
    os_mutex_post(&radar_mutex);
    return 0;
}

static void r60_feed_byte(u8 byte)
{
    u16 data_len;
    u16 full_len;

    if (parse_len == 0 && byte != R60_FRAME_HEADER1) {
        return;
    }

    if (parse_len == 1 && byte != R60_FRAME_HEADER2) {
        parse_len = (byte == R60_FRAME_HEADER1) ? 1 : 0;
        parse_buf[0] = R60_FRAME_HEADER1;
        return;
    }

    if (parse_len >= sizeof(parse_buf)) {
        parse_len = 0;
        return;
    }

    parse_buf[parse_len++] = byte;

    if (parse_len < 6) {
        return;
    }

    data_len = ((u16)parse_buf[4] << 8) | parse_buf[5];
    full_len = (u16)(9 + data_len);
    if (full_len > sizeof(parse_buf)) {
        parse_len = 0;
        return;
    }

    if (parse_len < full_len) {
        return;
    }

    r60_parse_frame(parse_buf, full_len);
    parse_len = 0;
}

int radar_r60abd1_input_bytes(const u8 *data, u16 len)
{
    if (!data || !len) {
        return -1;
    }

    for (u16 i = 0; i < len; i++) {
        r60_feed_byte(data[i]);
    }
    return 0;
}

int radar_r60abd1_get_data(struct radar_r60abd1_data *out)
{
    if (!out) {
        return -1;
    }

    radar_lock_init();
    os_mutex_pend(&radar_mutex, 0);
    memcpy(out, &radar_data, sizeof(*out));
    os_mutex_post(&radar_mutex);
    return 0;
}

int radar_r60abd1_send_command(u8 ctrl, u8 cmd, u8 value)
{
    u8 command[10];
    u8 checksum = 0;

    if (!radar_uart_hdl) {
        return -1;
    }

    command[0] = R60_FRAME_HEADER1;
    command[1] = R60_FRAME_HEADER2;
    command[2] = ctrl;
    command[3] = cmd;
    command[4] = 0x00;
    command[5] = 0x01;
    command[6] = value;

    for (u8 i = 0; i < 7; i++) {
        checksum += command[i];
    }
    command[7] = checksum;
    command[8] = R60_FRAME_TAIL1;
    command[9] = R60_FRAME_TAIL2;

    return dev_write(radar_uart_hdl, command, sizeof(command));
}

#if CONFIG_RADAR_R60ABD1_ENABLE
static void radar_r60abd1_uart_task(void *priv)
{
    u8 recv_buf[64];
    int len;
    u32 timeout_ms = 500;

    radar_uart_hdl = dev_open(CONFIG_RADAR_R60ABD1_UART_NAME, NULL);
    if (!radar_uart_hdl) {
        printf("[R60] open %s fail\n", CONFIG_RADAR_R60ABD1_UART_NAME);
        return;
    }

    dev_ioctl(radar_uart_hdl, UART_SET_CIRCULAR_BUFF_ADDR, (int)radar_uart_cbuf);
    dev_ioctl(radar_uart_hdl, UART_SET_CIRCULAR_BUFF_LENTH, sizeof(radar_uart_cbuf));
    dev_ioctl(radar_uart_hdl, UART_SET_RECV_BLOCK, 1);
    dev_ioctl(radar_uart_hdl, UART_SET_RECV_TIMEOUT, timeout_ms);
    dev_ioctl(radar_uart_hdl, UART_START, 0);

    printf("[R60] radar uart start: %s\n", CONFIG_RADAR_R60ABD1_UART_NAME);

    while (1) {
        len = dev_read(radar_uart_hdl, recv_buf, sizeof(recv_buf));
        if (len > 0) {
            u32 now = timer_get_ms();

            radar_rx_bytes += len;
            if (now - radar_last_rx_log_ms >= 5000) {
                radar_last_rx_log_ms = now;
                printf("[R60] rx bytes=%u total=%u first=%02x %02x %02x %02x\n",
                       (u32)len, radar_rx_bytes,
                       recv_buf[0], len > 1 ? recv_buf[1] : 0,
                       len > 2 ? recv_buf[2] : 0, len > 3 ? recv_buf[3] : 0);
            }
            radar_r60abd1_input_bytes(recv_buf, (u16)len);
        } else {
            if (len == -1) {
                dev_ioctl(radar_uart_hdl, UART_FLUSH, 0);
            }
            os_time_dly(1);
        }
    }
}
#endif

int radar_r60abd1_init(void)
{
    radar_lock_init();

#if CONFIG_RADAR_R60ABD1_ENABLE
    if (radar_uart_pid) {
        return 0;
    }
    if (thread_fork("radar_r60", 18, 1024, 0, &radar_uart_pid,
                    radar_r60abd1_uart_task, NULL) != OS_NO_ERR) {
        printf("[R60] task start fail\n");
        return -1;
    }
#else
    printf("[R60] uart disabled, set CONFIG_RADAR_R60ABD1_ENABLE=1 after confirming pins\n");
#endif
    return 0;
}

static int radar_r60abd1_auto_init(void)
{
    return radar_r60abd1_init();
}
late_initcall(radar_r60abd1_auto_init);
