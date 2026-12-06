# AC7911BB 板级迁移配置清单

## 1. 文档范围

本文用于把当前智能语音设备工程从以下配置：

```c
#define CONFIG_BOARD_7916AB
#define CONFIG_BOARD_DEV_KIT
```

迁移到 AC7911BB。产品功能边界保持不变：

- R60ABD1 雷达
- 本地唤醒、云端语音和 TTS
- Wi-Fi
- BLE 配网及经典蓝牙接收

本文只列出迁移要求，不直接修改板级代码。所有引脚最终必须以 AC7911BB 新板原理图为准。

## 2. 当前配置与目标配置

| 项目 | 当前 AC7916AB | 目标 AC7911BB | 结论 |
|---|---|---|---|
| CPU 系列 | WL82 / AC791N | WL82 / AC791N | 工具链、CPU 宏和公共库不变 |
| Flash | 8 MB | 8 MB | 容量一致 |
| SDRAM | 8 MB | 8 MB | 容量一致，仍需核对颗粒及时序 |
| 板级实现 | `board_7916A.c` | `board_7911B.c` | 雷达 UART 必须移植 |
| 现有板型配置 | `CONFIG_BOARD_DEV_KIT` | 7911B 不支持该配置 | 必须切换为 `CONFIG_BOARD_DEVELOP` 或新增产品配置 |
| 雷达串口 | UART0，PA5/PA6，115200 | UART0 默认 PA3/PA4，1000000 | 必须修改 |
| 调试串口 | UART2，PB3 | UART2，PC6 | 按新板调试口确认 |
| 软件/硬件 I²C | PH0/PH1 | PC1/PC2 | 按新板确认 |
| 主麦 | MIC1，ADC 通道 1 | MIC1，ADC 通道 1 | 基础通道一致，仍需核对物理引脚 |
| DAC 静音 | PB2，有效低 | 默认无控制脚 `0xff` | 按功放电路修改 |
| 开机/ADKEY | PB1 | PB1 | 默认一致，需核对电阻网络 |

## 3. 必须修改的文件

### 3.1 `board/wl82/board_config.h`

第一阶段使用 SDK 的 7911B 开发板配置完成点亮时，建议改为：

```c
// #define CONFIG_BOARD_7916AB
#define CONFIG_BOARD_7911BB

// #define CONFIG_BOARD_DEV_KIT
#define CONFIG_BOARD_DEVELOP
```

要求：

1. 芯片型号宏只能启用一个。
2. 工程板型宏只能启用一个。
3. `CONFIG_BOARD_7911BB` 会派生出 `CONFIG_BOARD_7911B`，从而启用 `board_7911B.c`。
4. 不能保留 `CONFIG_BOARD_DEV_KIT`。`board_7911BB_cfg.h` 只包含 `DEVELOP` 和 `DUI` 两套配置，保留 `DEV_KIT` 会导致关键板级宏没有定义。

量产工程不建议长期使用通用的 `CONFIG_BOARD_DEVELOP`。推荐后续新增：

```text
board_7911B_smart_voice_cfg.h
CONFIG_BOARD_SMART_VOICE
```

将新板的所有引脚、音频通道和外设开关集中在产品配置中，避免继续修改 SDK 参考板配置。

### 3.2 `board/wl82/board_7911B.c`

#### 雷达 UART

当前 `board_7911B.c` 的 UART0 是：

```c
.baudrate = 1000000,
.port = PORTA_3_4,
.tx_pin = IO_PORTA_03,
.rx_pin = IO_PORTA_04,
.flags = UART_DEBUG,
```

R60ABD1 当前产品约定是 UART0、PA5/PA6、115200。应参照 `board_7916A.c` 改成条件配置：

```c
UART0_PLATFORM_DATA_BEGIN(uart0_data)
#if CONFIG_RADAR_R60ABD1_ENABLE
    .baudrate = 115200,
    .port = PORTA_5_6,
    .tx_pin = IO_PORTA_05,
    .rx_pin = IO_PORTA_06,
    .max_continue_recv_cnt = 1024,
    .idle_sys_clk_cnt = 500000,
    .clk_src = PLL_48M,
    .flags = 0,
#else
    .baudrate = 1000000,
    .port = PORTA_3_4,
    .tx_pin = IO_PORTA_03,
    .rx_pin = IO_PORTA_04,
    .max_continue_recv_cnt = 1024,
    .idle_sys_clk_cnt = 500000,
    .clk_src = PLL_48M,
    .flags = UART_DEBUG,
#endif
UART0_PLATFORM_DATA_END();
```

推荐继续沿用 PA5/PA6，原因是当前产品没有摄像头，`board_7911B.c` 中占用 PA5/PA6 的摄像头代码不会启用。最终仍要检查原理图上 PA5/PA6 是否被其他器件占用。

同时确认设备表继续注册：

```c
{"uart0", &uart_dev_ops, (void *)&uart0_data},
```

#### 板级硬编码引脚

以下配置目前直接写在 `board_7911B.c`，不能只改配置头：

| 功能 | 当前 7911B 参考配置 | 迁移要求 |
|---|---|---|
| HW I²C0 | PC1/PC2 | 按传感器/扩展器原理图确认 |
| SW I²C0 | PC1/PC2 | 与 HW I²C 只能按实际用途启用 |
| ADKEY | PB1，ADC 通道 3 | 核对按键电阻梯形网络 |
| 唤醒/开机键 | PB1 | 与 ADKEY 共用时保留现有上电判定逻辑 |
| PWM0 | PC1 | 与 I²C PC1 冲突；不用 PWM 时应不注册或不打开 |
| PWM1 | PC6 | 与默认调试 UART2 TX 冲突；不用 PWM 时应不注册或不打开 |
| DAC | 单通道模拟输出 | 按功放输入形式确认差分/单端和静音脚 |
| RTC 电源 | 外部 RTCVDD | 按新板电源连接确认 |

### 3.3 `board/wl82/board_7911B_develop_cfg.h` 或产品专用配置

如果第一阶段沿用 `CONFIG_BOARD_DEVELOP`，至少核对以下宏：

```c
#define TCFG_DEBUG_PORT                 IO_PORTC_06
#define TCFG_DAC_MUTE_PORT              0xff
#define TCFG_DAC_MUTE_VALUE             0
#define TCFG_DAC_MUTE_ENABLE            1

#define TCFG_SD0_ENABLE                 1
#define TCFG_ADKEY_ENABLE               1

#define CONFIG_AUDIO_ENC_SAMPLE_SOURCE  AUDIO_ENC_SAMPLE_SOURCE_MIC
#define TCFG_MIC_CHANNEL_MAP            LADC_CH_MIC1_P_N
#define TCFG_MIC_CHANNEL_NUM            1
#define TCFG_LINEIN_CHANNEL_MAP         LADC_CH_AUX3
#define TCFG_LINEIN_CHANNEL_NUM         1
```

建议按照产品实际功能明确写出以下关闭项，避免从 `app_config.h` 继承到不期望的默认值：

```c
#define TCFG_PC_ENABLE          0
#define TCFG_UDISK_ENABLE       0
#define TCFG_HOST_AUDIO_ENABLE  0
#define TCFG_HID_HOST_ENABLE    0
#define TCFG_VIR_UDISK_ENABLE   0
```

如果产品不使用 SD 卡，将 `TCFG_SD0_ENABLE` 改为 `0`，并检查提示音和升级资源是否全部来自内置 Flash。

## 4. 各模块迁移要求

### 4.1 雷达模块

必须修改：

- 在 `board_7911B.c` 中为 UART0 加入雷达的 115200、PA5/PA6配置。
- 保持 `app/app_config.h`：

```c
#define CONFIG_RADAR_R60ABD1_ENABLE            1
#define CONFIG_RADAR_R60ABD1_UART_NAME         "uart0"
#define CONFIG_RADAR_R60ABD1_UART_RX_BUF_SIZE  512
```

如果原理图改用 UART1 或 UART2，则必须同时修改：

1. 对应 UART 的板级平台数据。
2. `CONFIG_RADAR_R60ABD1_UART_NAME`。
3. 调试串口，避免雷达与日志共用同一 UART。

通常不需要修改：

- `radar/r60abd1.c`
- `radar/r60abd1.h`
- BLE 雷达 TLV 协议

### 4.2 语音模块

必须依据原理图确认：

| 项目 | 7911B DEVELOP 默认值 | 验证内容 |
|---|---|---|
| 采样源 | 模拟 MIC | 新板是否使用模拟麦克风 |
| 主麦通道 | MIC1 / ADC 1 | P/N 引脚是否与原理图一致 |
| 麦克风数量 | 1 | 当前 JLKWS 是否按单麦输入 |
| AEC 回采 | LINEIN AUX3 / ADC 3 | 是否连接 DAC 回采电路 |
| MIC 增益 | 80 | 根据底噪、灵敏度和削波实测调整 |
| LINEIN 增益 | 60 | 根据 AEC 回采幅度实测调整 |
| DAC 静音 | `0xff` | 如果有功放 EN/MUTE，必须改成真实 GPIO 和有效电平 |

当前产品使用 `JLKWS_ALGORITHM`，不要因为 7911B 参考配置里存在 DUI/AISP 配置而启用 `CONFIG_BOARD_DUI`。否则会重新带入已移除的 DUI 功能和不同的多麦参数。

通常不需要修改：

- `audio/voice_session.c`
- `audio/audio_capture.c`
- `audio/audio_uplink.c`
- `audio/tts_player.c`
- `apps/common/asr/jlkws/`

### 4.3 Wi-Fi 模块

同属 WL82/AC791N 系列，以下应用层通常不修改：

- `network/wifi_manager.c`
- `network/wifi_credentials.c`
- `server/websocket_client.c`

新板必须验证：

- 24 MHz 晶振和系统时钟是否匹配。
- Wi-Fi 天线、匹配网络和 RF 供电。
- 首次联网、DHCP、断线重连和 MAC 地址持久化。
- 雷达持续串口接收时 Wi-Fi 吞吐和丢包情况。

`CONFIG_WEBSOCKET_CONFIG_BOARD_TYPE` 是服务器协议字段，不是单纯的本地板名。只有服务端确认支持新值后，才将 `ac79n-wifi-story-machine` 改为 AC7911BB 对应标识。

### 4.4 蓝牙模块

应用层协议和经典蓝牙代码通常不需要修改：

- `bluetooth/ble/ble_tlv.c`
- `bluetooth/classic/bt_manager.c`
- `bluetooth/classic/bt_a2dp.c`
- `bluetooth/classic/bt_hfp.c`
- `apps/common/ble/le_net_cfg.c`

需要验证：

- BLE 广播、连接、配网和雷达数据上报。
- 经典蓝牙 A2DP、HFP、AVRCP。
- Wi-Fi 与蓝牙同时工作时的射频共存。
- 新板天线和匹配网络的 RF 性能。

保留的 `apps/common/ble/le_net_central.c` 不属于这次换板修改范围。

### 4.5 按键、存储和 I²C

- PB1 同时作为 ADKEY 和低功耗唤醒口。原理图若不是这种设计，要同时修改 `adkey_data`、`PORT_WAKEUP_IO` 和烧录配置中的 `RESET`。
- 7911B DEVELOP 默认打开 SD0，使用 D 组、单线、24 MHz。产品不用 SD 时应关闭。
- I²C 默认 PC1/PC2；如果连接其他传感器，要确认地址、上拉电阻和电压域。
- 禁用的按键类型应继续保持 `0`：IOKEY、IRKEY、RDEC、PLCNT、CTMU。

## 5. Flash、SDRAM和烧录配置

`board_7911BB_cfg.h` 已定义：

```c
#define __FLASH_SIZE__  (8 * 1024 * 1024)
#define __SDRAM_SIZE__  (8 * 1024 * 1024)
```

这与当前 `cpu/wl82/tools/isd_config.ini` 的以下配置一致：

```ini
FLASH_SIZE=8M
CHIP_NAME=AC791N
ENABLE_SDRAM=1
SDRAM_SIZE=8M
OSC_FREQ=24MHz
```

如果实际 AC7911BB 板上的 Flash 或 SDRAM 颗粒不是 8 MB，必须同时修改配置头和 `isd_config.ini`，不能只改一处。

还要依据硬件核对：

- `SPI=4_1_0_0` 是否与 Flash 接线及颗粒支持一致。
- SDRAM 类型、列地址、刷新周期和时序参数。
- `RESET=PB01_08_0` 是否仍与开机键设计一致。
- VDDIO、DVDD、DCDC14 电压档位。
- 量产 PID。目前的 `PID=AC791N_STORY` 是历史值，修改前要确认烧录和升级工具是否依赖它。

## 6. Makefile、IDE和公共模块

切换到 SDK 已存在的 `board_7911B.c` 时：

- 根 Makefile 目标不变：`ac791n_smart_voice_device`。
- `CONFIG_CPU_WL82` 不变。
- `board_7911B.c` 已在产品 Makefile 中，无需新增源文件。
- VS Code includePath 不需要因 7911BB 改型而调整。

只有新增 `board_7911B_smart_voice_cfg.h` 或新的板级 `.c` 文件时，才需要同步：

- `board/wl82/Makefile`
- `AC791N_SMART_VOICE_DEVICE.cbp`
- `board_config.h` 中的 include 和选择宏

`apps/common`、Wi-Fi、蓝牙、语音协议和雷达协议代码不应因为芯片封装切换而复制一份。

## 7. 推荐实施顺序

1. 备份 AC7916AB 可工作的固件和串口日志。
2. 将板型切到 `CONFIG_BOARD_7911BB + CONFIG_BOARD_DEVELOP`，先做 clean 构建。
3. 修改 `board_7911B.c` 的雷达 UART0。
4. 核对 Flash、SDRAM、晶振、电压和烧录参数。
5. 上板只验证供电、复位、下载和调试串口。
6. 验证 SDRAM 全容量读写和长时间稳定性。
7. 验证 DAC、功放静音、MIC 原始采样和本地唤醒。
8. 验证雷达 UART 帧、校验错误计数和持续接收。
9. 验证 Wi-Fi 联网、WebSocket、语音上下行。
10. 验证 BLE 配网、雷达上报、A2DP 和 HFP。
11. 做 Wi-Fi、蓝牙、雷达和语音同时工作的压力测试。
12. 配置稳定后，将 `DEVELOP` 配置收敛为产品专用板级配置。

每次调整板级宏或内存布局后都必须执行：

```powershell
.\tools\utils\make.exe clean_ac791n_smart_voice_device
.\tools\utils\make.exe ac791n_smart_voice_device
```

## 8. 上板验收清单

- [ ] AC7911BB 可以稳定下载和启动
- [ ] Flash 容量、擦写和资源地址正确
- [ ] SDRAM 8 MB 测试通过，无随机崩溃
- [ ] 调试 UART 与雷达 UART 不冲突
- [ ] 雷达连续运行 30 分钟无大量校验错误
- [ ] MIC 通道、增益和底噪正常
- [ ] 本地唤醒、云端语音、TTS 正常
- [ ] DAC 和功放无爆音，静音脚逻辑正确
- [ ] Wi-Fi 联网、重连和 WebSocket 正常
- [ ] BLE 配网及雷达 TLV 上报正常
- [ ] A2DP、HFP 和音量同步正常
- [ ] 低功耗唤醒及长按开机正常
- [ ] Wi-Fi + 蓝牙 + 雷达 + 语音并发压力测试通过

## 9. 迁移结论

AC7911BB 与当前 AC7916AB 同属 WL82/AC791N 系列，且默认都是 8 MB Flash + 8 MB SDRAM，因此网络、蓝牙、语音业务和雷达协议层可以保持不变。迁移工作的核心是：

1. 正确选择 `CONFIG_BOARD_7911BB` 和可用的板型配置。
2. 把 R60ABD1 UART 平台数据移植到 `board_7911B.c`。
3. 根据新板原理图重新核对音频、I²C、按键、功放和电源引脚。
4. 保证配置头与烧录工具中的 Flash、SDRAM、晶振和复位参数一致。

