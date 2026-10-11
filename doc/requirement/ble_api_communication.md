# 蓝牙数据传输协议 API 通信文档

## 概述

本文档定义固件与蓝牙小程序之间的 BLE GATT 通信 API，基于 TLV 二进制帧协议。所有业务数据统一封装为 TLV 帧，通过 GATT Notify 分包发送。命令响应以 `TLV_RESULT_CODE` 表达结果，具体文案由小程序根据错误码/状态码映射。

---

## 一、GATT 服务与特征

### 1.1 Radar Data Service（雷达数据服务）

| 别名 | UUID | 属性 | 方向 | 职责 |
|------|------|------|------|------|
| Service | `a8c1e5c0-3d5d-4a9d-8d5e-7c8b6a4e2f1a` | Primary Service | - | 雷达数据服务 |
| `a1` | `beb5483e-36e1-4688-b7f5-ea07361b26a1` | NOTIFY | 设备→客户端 | 连续雷达数据流推送 |
| `a2` | `beb5483e-36e1-4688-b7f5-ea07361b26a2` | NOTIFY | 设备→客户端 | 雷达状态主动推送 |

### 1.2 Device Config Service（设备配置服务）

| 别名 | UUID | 属性 | 方向 | 职责 |
|------|------|------|------|------|
| Service | `a8c1e5c0-3d5d-4a9d-8d5e-7c8b6a4e2f1b` | Primary Service | - | 设备配置服务 |
| `b1` | `beb5483e-36e1-4688-b7f5-ea07361b26b1` | WRITE | 客户端→设备 | 命令写入通道 |
| `b2` | `beb5483e-36e1-4688-b7f5-ea07361b26b2` | NOTIFY | 设备→客户端 | 命令响应通道 |
| `b3` | `beb5483e-36e1-4688-b7f5-ea07361b26b3` | NOTIFY | 设备→客户端 | 设备信息与状态主动推送 |

### 1.3 通道职责

| 通道 | 方向 | 匹配模式 | 说明 |
|------|------|----------|------|
| `b1` | 写 | 请求→响应 | 客户端发送命令 |
| `b2` | Notify | 请求→响应 | 设备返回命令响应，按 `seq` 匹配 |
| `a1` | Notify | 仅推送 | 连续雷达数据流，不做请求匹配 |
| `a2` | Notify | 仅推送 | 雷达状态推送，不做请求匹配 |
| `b3` | Notify | 仅推送 | 设备信息/状态推送，不做请求匹配 |

---

## 二、二进制帧格式

### 2.1 帧结构

```
┌──────┬──────┬───────┬─────┬─────┬───────┬───────┬─────────┬───────┬───────┐
│ SOF1 │ SOF2 │  VER  │ CMD │ SEQ │ LEN_H │ LEN_L │ PAYLOAD │ CRC_H │ CRC_L │
│ 1B   │ 1B   │  1B   │ 1B  │ 1B  │  1B   │  1B   │  N B    │  1B   │  1B   │
└──────┴──────┴───────┴─────┴─────┴───────┴───────┴─────────┴───────┴───────┘
```

| 字段 | 偏移 | 长度 | 说明 |
|------|------|------|------|
| `SOF1` | 0 | 1 | 帧头，固定 `0xAA` |
| `SOF2` | 1 | 1 | 帧头，固定 `0x55` |
| `VERSION` | 2 | 1 | 协议版本，当前 `0x01` |
| `CMD` | 3 | 1 | 命令码，详见命令码表 |
| `SEQ` | 4 | 1 | 序列号，请求响应匹配用；主动推送固定 `0x00` |
| `LEN` | 5-6 | 2 | PAYLOAD 长度，大端序 |
| `PAYLOAD` | 7 | N | TLV 编码数据区，见 TLV 编码 |
| `CRC` | 7+N | 2 | CRC16-CCITT，大端序 |

**CRC 计算范围**：从 `VERSION` 到 `PAYLOAD` 末尾（不含 SOF1/SOF2 和 CRC 自身）。

### 2.2 TLV 编码

```
┌────────┬───────┬───────┬─────────┐
│  TYPE  │ LEN_H │ LEN_L │  VALUE  │
│  1B    │  1B   │  1B   │  N B    │
└────────┴───────┴───────┴─────────┘
```

`LEN` 为大端序，`VALUE` 长度由 `LEN` 指定。

### 2.3 Notify 分包

固件通过 `sendFrameToBLE()` 发送 Notify，单帧可能超过 BLE 单包大小（当前固定 20 字节兼容模式）。客户端必须为每个 Notify 特征分别维护重组 buffer：

| 通道 | 独立 Buffer | 说明 |
|------|-------------|------|
| `a1` | `a1Buffer` | 连续数据流重组 |
| `a2` | `a2Buffer` | 雷达状态重组 |
| `b2` | `b2Buffer` | 命令响应重组 |
| `b3` | `b3Buffer` | 设备信息/状态重组 |

---

## 三、API 命令

### 3.1 命令码总览

#### 系统命令

| 命令 | 值 | 通道 | 说明 |
|------|------|------|------|
| `CMD_PING` | `0x01` | b1→b2 | Ping 请求/响应 |

#### 雷达与状态命令

| 命令 | 值 | 通道 | 说明 |
|------|------|------|------|
| `CMD_QUERY_STATUS` | `0x10` | b1→b2 | 查询设备概览 |
| `CMD_QUERY_RADAR` | `0x12` | b1→b2 | 查询雷达数据快照 |
| `CMD_START_CONTINUOUS` | `0x14` | b1→b2 | 启动连续数据推送 |
| `CMD_STOP_CONTINUOUS` | `0x16` | b1→b2 | 停止连续数据推送 |
| `CMD_RADAR_SLEEP_QUERY` | `0x17` | b1→b2 | 雷达睡眠/综合状态查询开关 |
| `CMD_CONTINUOUS_PUSH` | `0x18` | a1 | 连续雷达数据主动推送 |
| `CMD_DEVICE_INFO_PUSH` | `0x19` | b3 | 设备信息/状态主动推送 |
| `CMD_RADAR_STATUS_PUSH` | `0x1A` | a2 | 雷达状态主动推送 |

#### WiFi 命令

| 命令 | 值 | 通道 | 说明 |
|------|------|------|------|
| `CMD_WIFI_SCAN` | `0x20` | b1→b2 | WiFi 扫描 |
| `CMD_WIFI_CONFIG` | `0x22` | b1→b2 | WiFi 配网 |
| `CMD_GET_SAVED_WIFI` | `0x24` | b1→b2 | 查询已保存 WiFi |
| `CMD_DELETE_SAVED_WIFI` | `0x26` | b1→b2 | 删除已保存 WiFi |

#### 通用命令

| 命令 | 值 | 通道 | 说明 |
|------|------|------|------|
| `CMD_ERROR_RESP` | `0x7E` | b2 | 协议层错误响应 |

---

### 3.2 API 详细定义

#### 3.2.1 CMD_PING（0x01）— Ping

**请求**（b1 写入）：

```
PAYLOAD: 空
```

**响应**（b2 Notify）：

```
PAYLOAD: TLV_RESULT_CODE = SUCCESS
```

**示例帧**：

```
请求: AA 55 01 01 01 00 00 XX XX
响应: AA 55 01 01 01 00 03 02 00 01 00 XX XX
```

---

#### 3.2.2 CMD_QUERY_STATUS（0x10）— 查询设备概览

**请求**（b1 写入）：

```
PAYLOAD: 空
```

**响应**（b2 Notify）：

| TLV | 类型 | 必选 | 说明 |
|-----|------|------|------|
| `TLV_RESULT_CODE` | uint8 | 是 | 结果码 |
| `TLV_PROTOCOL_VERSION` | string | 是 | 协议版本 |
| `TLV_FIRMWARE_VERSION` | string | 是 | 固件版本 |
| `TLV_DEVICE_TYPE` | string | 是 | 设备类型 |
| `TLV_MAC_ADDRESS` | string | 是 | MAC 地址 |
| `TLV_DEVICE_SN` | uint64 | 否 | 设备序列号，仅存在时发送 |
| `TLV_WIFI_CONFIGURED` | uint8 | 是 | 是否保存过 WiFi |
| `TLV_WIFI_CONNECTED` | uint8 | 是 | WiFi 是否已连接 |
| `TLV_IP_ADDRESS` | string | 否 | IP 地址，仅 WiFi 已连接时发送 |
| `TLV_WIFI_STATUS` | uint8 | 否 | WiFi 状态，存在时发送 |
| `TLV_MQTT_STATUS` | uint8 | 否 | MQTT 状态，存在时发送 |
| `TLV_RADAR_SLEEP_STATUS` | uint8 | 否 | 雷达睡眠查询状态，存在时发送 |

**响应示例（WiFi 已连接场景）**：

```text
PAYLOAD:
  TLV_RESULT_CODE        = SUCCESS (0x00)
  TLV_PROTOCOL_VERSION   = "1.0"
  TLV_FIRMWARE_VERSION   = "2.1.3"
  TLV_DEVICE_TYPE        = "R60ABD1"
  TLV_MAC_ADDRESS        = "AA:BB:CC:DD:EE:FF"
  TLV_WIFI_CONFIGURED    = 1
  TLV_WIFI_CONNECTED     = 1
  TLV_IP_ADDRESS         = "192.168.1.100"
  TLV_WIFI_STATUS        = WIFI_CONNECTED (0x12)
  TLV_MQTT_STATUS        = DEV_MQTT_CONNECTED (0x22)
  TLV_RADAR_SLEEP_STATUS = RADAR_SLEEP_QUERY_ENABLED (0x31)
```

---

#### 3.2.3 CMD_QUERY_RADAR（0x12）— 查询雷达数据快照

**请求**（b1 写入）：

```
PAYLOAD: 空
```

**响应**（b2 Notify）：

| TLV | 类型 | 必选 | 说明 |
|-----|------|------|------|
| `TLV_RESULT_CODE` | uint8 | 是 | 结果码 |
| `TLV_PRESENCE` | uint8 | 是 | 是否有人（0=无人，1=有人） |
| `TLV_HEART_RATE_X10` | uint16 | 否 | 心率×10，有人时发送 |
| `TLV_BREATH_RATE_X10` | uint16 | 否 | 呼吸率×10，有人时发送 |
| `TLV_MOTION` | uint8 | 否 | 运动状态，有人时发送 |
| `TLV_DISTANCE_CM` | uint16 | 否 | 距离(cm)，有人时发送 |
| `TLV_POS_X_MM` | int16 | 否 | X 坐标(mm) |
| `TLV_POS_Y_MM` | int16 | 否 | Y 坐标(mm) |
| `TLV_POS_Z_MM` | int16 | 否 | Z 坐标(mm) |
| `TLV_BODY_MOVEMENT` | uint8 | 否 | 体动状态 |

**响应示例（有人场景）**：

```text
PAYLOAD:
  TLV_RESULT_CODE  = SUCCESS (0x00)
  TLV_PRESENCE     = 1
  TLV_HEART_RATE_X10 = 720 (实际心率 72.0)
  TLV_BREATH_RATE_X10 = 180 (实际呼吸率 18.0)
  TLV_MOTION       = 0 (静止)
  TLV_DISTANCE_CM  = 150
  TLV_POS_X_MM     = 200
  TLV_POS_Y_MM     = -50
  TLV_POS_Z_MM     = 0
  TLV_BODY_MOVEMENT = 0
```

---

#### 3.2.4 CMD_START_CONTINUOUS（0x14）— 启动连续推送

**请求**（b1 写入）：

| TLV | 类型 | 必选 | 说明 |
|-----|------|------|------|
| `TLV_INTERVAL_MS` | uint16 | 否 | 推送间隔，单位 ms，默认 500ms |

**响应**（b2 Notify）：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_RESULT_CODE` | uint8 | 结果码 |

**说明**：启动后，设备通过 `a1` 通道推送 `CMD_CONTINUOUS_PUSH` 数据帧，通过 `a2` 通道推送 `CMD_RADAR_STATUS_PUSH` 数据帧。

---

#### 3.2.5 CMD_STOP_CONTINUOUS（0x16）— 停止连续推送

**请求**（b1 写入）：

```
PAYLOAD: 空
```

**响应**（b2 Notify）：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_RESULT_CODE` | uint8 | 结果码 |

**说明**：停止后，设备不再推送 `a1` 和 `a2` 数据。设备断开连接时自动停止，重连后需重新发送此命令。

---

#### 3.2.6 CMD_RADAR_SLEEP_QUERY（0x17）— 雷达睡眠/综合状态查询开关

**请求**（b1 写入）：

| TLV | 类型 | 必选 | 说明 |
|-----|------|------|------|
| `TLV_RADAR_SLEEP_ENABLED` | uint8 | 是 | `0`=关闭，`1`=开启 |

**响应**（b2 Notify）：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_RESULT_CODE` | uint8 | 结果码 |
| `TLV_RADAR_SLEEP_ENABLED` | uint8 | 当前开关状态 |

**主动推送**：开关状态变化时，设备通过 `b3` 推送 `TLV_DEVICE_STATUS`。

---

#### 3.2.7 CMD_WIFI_SCAN（0x20）— WiFi 扫描

**请求**（b1 写入）：

```
PAYLOAD: 空
```

**异步响应**（b2 Notify）：

**第一阶段（立即返回）**：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_RESULT_CODE` | uint8 | `PROCESSING (0x01)` |

**第二阶段（扫描完成）**：

| TLV | 类型 | 必选 | 说明 |
|-----|------|------|------|
| `TLV_RESULT_CODE` | uint8 | 是 | 结果码 |
| `TLV_WIFI_COUNT` | uint16 | 否 | WiFi 数量，成功时发送 |
| `TLV_WIFI_ITEM` | block | 否 | WiFi 条目，可重复多个 |

每个 `TLV_WIFI_ITEM` 内部包含：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_SSID` | string | WiFi 名称 |
| `TLV_RSSI` | int8 | 信号强度(dBm) |
| `TLV_SECURITY` | uint8 | 加密类型，见 WifiSecurityType |

**响应示例**：

```text
第一阶段:
  TLV_RESULT_CODE = PROCESSING (0x01)

第二阶段:
  TLV_RESULT_CODE = SUCCESS (0x00)
  TLV_WIFI_COUNT  = 2
  TLV_WIFI_ITEM:
    TLV_SSID     = "MyWiFi-5G"
    TLV_RSSI     = -45
    TLV_SECURITY = WPA2 (3)
  TLV_WIFI_ITEM:
    TLV_SSID     = "Guest-Network"
    TLV_RSSI     = -72
    TLV_SECURITY = OPEN (0)
```

---

#### 3.2.8 CMD_WIFI_CONFIG（0x22）— WiFi 配网

**请求**（b1 写入）：

| TLV | 类型 | 必选 | 说明 |
|-----|------|------|------|
| `TLV_SSID` | string | 是 | WiFi SSID |
| `TLV_PASSWORD` | string | 是 | WiFi 密码 |

**异步响应**（b2 Notify）：

**第一阶段（立即返回）**：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_RESULT_CODE` | uint8 | `PROCESSING (0x01)` |
| `TLV_SSID` | string | 正在连接的 SSID |

**第二阶段（配网完成）**：

| TLV | 类型 | 必选 | 说明 |
|-----|------|------|------|
| `TLV_RESULT_CODE` | uint8 | 是 | 结果码 |
| `TLV_SSID` | string | 否 | 成功时发送 |
| `TLV_IP_ADDRESS` | string | 否 | 成功时发送 |

**常见错误码**：`ERR_WIFI_WRONG_PASSWORD (0x22)`、`ERR_WIFI_SSID_NOT_FOUND (0x21)`、`ERR_WIFI_SIGNAL_WEAK (0x25)`

---

#### 3.2.9 CMD_GET_SAVED_WIFI（0x24）— 查询已保存 WiFi

**请求**（b1 写入）：

```
PAYLOAD: 空
```

**响应**（b2 Notify）：

| TLV | 类型 | 必选 | 说明 |
|-----|------|------|------|
| `TLV_RESULT_CODE` | uint8 | 是 | 结果码 |
| `TLV_WIFI_COUNT` | uint16 | 是 | WiFi 数量 |
| `TLV_WIFI_ITEM` | block | 否 | WiFi 条目，每个至少包含 `TLV_SSID` |

---

#### 3.2.10 CMD_DELETE_SAVED_WIFI（0x26）— 删除已保存 WiFi

**请求**（b1 写入）：

| TLV | 类型 | 必选 | 说明 |
|-----|------|------|------|
| `TLV_SSID` | string | 是 | 要删除的 WiFi SSID |

**响应**（b2 Notify）：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_RESULT_CODE` | uint8 | 结果码 |

---

## 四、主动推送

### 4.1 a1 通道 — CMD_CONTINUOUS_PUSH（0x18）连续雷达数据推送

**触发条件**：`CMD_START_CONTINUOUS` 成功后，按 `TLV_INTERVAL_MS` 间隔推送。

**帧结构**：

```
cmd = CMD_CONTINUOUS_PUSH (0x18)
seq = 设备侧自增
```

**TLV 列表**：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_TIMESTAMP` | uint32 | 时间戳 |
| `TLV_PRESENCE` | uint8 | 是否有人（0/1） |
| `TLV_HEART_RATE_X10` | uint16 | 心率×10 |
| `TLV_BREATH_RATE_X10` | uint16 | 呼吸率×10 |
| `TLV_MOTION` | uint8 | 运动状态 |
| `TLV_DISTANCE_CM` | uint16 | 距离(cm) |
| `TLV_HEART_WAVEFORM` | uint8 | 心跳波形（int8+128） |
| `TLV_BREATH_WAVEFORM` | uint8 | 呼吸波形（int8+128） |

---

### 4.2 a2 通道 — CMD_RADAR_STATUS_PUSH（0x1A）雷达状态推送

**触发条件**：`CMD_START_CONTINUOUS` 成功后，每 200ms 推送。

**帧结构**：

```
cmd = CMD_RADAR_STATUS_PUSH (0x1A)
seq = 0x00
```

**TLV 列表**：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_DISTANCE_CM` | uint16 | 距离(cm) |
| `TLV_POS_X_MM` | int16 | X 坐标(mm) |
| `TLV_POS_Y_MM` | int16 | Y 坐标(mm) |
| `TLV_POS_Z_MM` | int16 | Z 坐标(mm) |
| `TLV_BODY_MOVEMENT` | uint8 | 体动状态 |

---

### 4.3 b3 通道 — CMD_DEVICE_INFO_PUSH（0x19）设备信息/状态推送

**触发条件**：BLE 连接建立时同步；WiFi/MQTT/雷达状态变化时推送。

**帧结构**：

```
cmd = CMD_DEVICE_INFO_PUSH (0x19)
seq = 0x00
```

**状态推送 TLV**：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_DEVICE_STATUS` | uint8 | 设备状态码 |

**设备信息推送 TLV**：

| TLV | 类型 | 说明 |
|-----|------|------|
| `TLV_RESULT_CODE` | uint8 | 结果码 |
| `TLV_PROTOCOL_VERSION` | string | 协议版本 |
| `TLV_FIRMWARE_VERSION` | string | 固件版本 |
| `TLV_DEVICE_TYPE` | string | 设备类型 |
| `TLV_MAC_ADDRESS` | string | MAC 地址 |
| `TLV_DEVICE_SN` | uint64 | 设备序列号（仅存在时） |

---

## 五、TLV 类型码定义

### 5.1 设备信息 TLV（0x01-0x0F）

| 常量 | 值 | 类型 | 说明 |
|------|------|------|------|
| `TLV_RESULT_CODE` | `0x02` | uint8 | 结果码 |
| `TLV_TIMESTAMP` | `0x04` | uint32 | 时间戳 |
| `TLV_PROTOCOL_VERSION` | `0x05` | string | 协议版本 |
| `TLV_DEVICE_SN` | `0x06` | uint64 | 设备序列号，仅存在时发送 |
| `TLV_FIRMWARE_VERSION` | `0x07` | string | 固件版本 |
| `TLV_DEVICE_TYPE` | `0x08` | string | 设备类型 |
| `TLV_MAC_ADDRESS` | `0x09` | string | MAC 地址 |

### 5.2 雷达数据 TLV（0x10-0x1F）

| 常量 | 值 | 类型 | 说明 |
|------|------|------|------|
| `TLV_HEART_RATE_X10` | `0x10` | uint16 | 心率×10（如 720 表示 72.0 bpm） |
| `TLV_BREATH_RATE_X10` | `0x11` | uint16 | 呼吸率×10（如 180 表示 18.0 次/分） |
| `TLV_PRESENCE` | `0x12` | uint8 | 存在检测（0=无人，1=有人） |
| `TLV_MOTION` | `0x13` | uint8 | 运动状态 |
| `TLV_SLEEP_STATE` | `0x14` | uint8 | 睡眠状态 |
| `TLV_DISTANCE_CM` | `0x15` | uint16 | 距离，单位 cm |
| `TLV_POS_X_MM` | `0x16` | int16 | X 坐标，单位 mm |
| `TLV_POS_Y_MM` | `0x17` | int16 | Y 坐标，单位 mm |
| `TLV_POS_Z_MM` | `0x18` | int16 | Z 坐标，单位 mm |
| `TLV_BODY_MOVEMENT` | `0x19` | uint8 | 体动状态 |

### 5.3 WiFi TLV（0x20-0x2F）

| 常量 | 值 | 类型 | 说明 |
|------|------|------|------|
| `TLV_SSID` | `0x20` | string | WiFi SSID |
| `TLV_PASSWORD` | `0x21` | string | WiFi 密码 |
| `TLV_WIFI_COUNT` | `0x22` | uint16 | WiFi 扫描结果数量 |
| `TLV_WIFI_ITEM` | `0x23` | block | WiFi 条目（嵌套 TLV） |
| `TLV_RSSI` | `0x24` | int8 | 信号强度(dBm) |
| `TLV_SECURITY` | `0x25` | uint8 | 加密类型，见 WifiSecurityType |

### 5.4 控制与状态 TLV（0x30-0x3F）

| 常量 | 值 | 类型 | 说明 |
|------|------|------|------|
| `TLV_INTERVAL_MS` | `0x31` | uint16 | 推送间隔，单位 ms |
| `TLV_RADAR_SLEEP_ENABLED` | `0x32` | uint8 | 雷达睡眠查询开关（0=关，1=开） |
| `TLV_DEVICE_STATUS` | `0x33` | uint8 | 设备状态码（b3 推送） |
| `TLV_WIFI_STATUS` | `0x34` | uint8 | WiFi 状态 |
| `TLV_MQTT_STATUS` | `0x35` | uint8 | MQTT 状态 |
| `TLV_RADAR_SLEEP_STATUS` | `0x36` | uint8 | 雷达睡眠查询状态 |

### 5.5 通用消息 TLV（0x40-0x4F）

| 常量 | 值 | 类型 | 说明 |
|------|------|------|------|
| `TLV_IP_ADDRESS` | `0x41` | string | IP 地址 |
| `TLV_WIFI_CONFIGURED` | `0x42` | uint8 | 是否保存过 WiFi（0/1） |
| `TLV_WIFI_CONNECTED` | `0x43` | uint8 | WiFi 是否已连接（0/1） |
| `TLV_ECHO_CONTENT` | `0x44` | string | Echo 内容 |

### 5.6 波形 TLV（0x60-0x6F）

| 常量 | 值 | 类型 | 说明 |
|------|------|------|------|
| `TLV_HEART_WAVEFORM` | `0x60` | uint8 | 心跳波形（原始 int8 + 128） |
| `TLV_BREATH_WAVEFORM` | `0x61` | uint8 | 呼吸波形（原始 int8 + 128） |

---

## 六、结果码

| 常量 | 值 | 说明 |
|------|------|------|
| `SUCCESS` | `0x00` | 成功 |
| `PROCESSING` | `0x01` | 命令已接收，等待最终结果 |
| `ERR_PROTO_CMD_UNKNOWN` | `0x13` | 未知命令 |
| `ERR_PROTO_PARAM_MISSING` | `0x14` | 参数缺失 |
| `ERR_PROTO_PARAM_INVALID` | `0x15` | 参数非法 |
| `ERR_PROTO_BUSY` | `0x16` | 设备忙，稍后重试 |
| `ERR_PROTO_FRAME_TOO_LARGE` | `0x18` | 请求帧过大 |
| `ERR_WIFI_SCAN_TIMEOUT` | `0x20` | WiFi 扫描超时 |
| `ERR_WIFI_SSID_NOT_FOUND` | `0x21` | 未找到 SSID |
| `ERR_WIFI_WRONG_PASSWORD` | `0x22` | WiFi 密码错误 |
| `ERR_WIFI_SIGNAL_WEAK` | `0x25` | WiFi 信号弱 |
| `ERR_WIFI_BUSY` | `0x26` | WiFi 忙 |
| `ERR_DEV_STATE_INVALID` | `0x40` | 当前设备状态不允许 |
| `ERR_DEV_STORAGE_FAIL` | `0x41` | 存储失败 |
| `ERR_DEV_QUEUE_FULL` | `0x42` | 队列已满 |

---

## 七、设备状态码

### 7.1 WiFi 状态

| 常量 | 值 | 说明 |
|------|------|------|
| `WIFI_DISCONNECTED` | `0x10` | WiFi 断开 |
| `WIFI_CONNECTING` | `0x11` | WiFi 连接中 |
| `WIFI_CONNECTED` | `0x12` | WiFi 已连接 |
| `WIFI_FAILED` | `0x13` | WiFi 连接失败 |

### 7.2 MQTT 状态

| 常量 | 值 | 说明 |
|------|------|------|
| `DEV_MQTT_DISCONNECTED` | `0x20` | MQTT 断开 |
| `DEV_MQTT_CONNECTING` | `0x21` | MQTT 连接中 |
| `DEV_MQTT_CONNECTED` | `0x22` | MQTT 已连接 |
| `DEV_MQTT_FAILED` | `0x23` | MQTT 连接失败 |

### 7.3 雷达睡眠查询状态

| 常量 | 值 | 说明 |
|------|------|------|
| `RADAR_SLEEP_QUERY_DISABLED` | `0x30` | 雷达睡眠/综合状态查询关闭 |
| `RADAR_SLEEP_QUERY_ENABLED` | `0x31` | 雷达睡眠/综合状态查询开启 |

---

## 八、WiFi 安全类型枚举

| 常量 | 值 | 说明 |
|------|------|------|
| `WIFI_SEC_OPEN` | `0` | 开放网络 |
| `WIFI_SEC_WEP` | `1` | WEP 加密 |
| `WIFI_SEC_WPA` | `2` | WPA 加密 |
| `WIFI_SEC_WPA2` | `3` | WPA2 加密 |
| `WIFI_SEC_WPA3` | `4` | WPA3 加密 |
| `WIFI_SEC_UNKNOWN` | `255` | 未知类型 |

---

## 九、响应模型

### 9.1 同步命令

```
客户端写 b1 → 设备从 b2 Notify 返回响应
```

响应帧：

```
cmd = 原命令码
seq = 请求 seq
payload = TLV_RESULT_CODE + 业务数据 TLV
```

失败时也使用原命令码响应，`TLV_RESULT_CODE` 为对应错误码。协议层无法归属具体业务命令的错误使用 `CMD_ERROR_RESP (0x7E)`。

### 9.2 异步命令

适用：`CMD_WIFI_SCAN`、`CMD_WIFI_CONFIG`

**阶段一**（立即返回）：

```
cmd = 原命令码
seq = 请求 seq
TLV_RESULT_CODE = PROCESSING (0x01)
```

**阶段二**（完成返回）：

```
cmd = 原命令码
seq = 请求 seq
TLV_RESULT_CODE = SUCCESS / 错误码
业务数据 TLV
```

客户端收到 `PROCESSING` 后不清除 pending 请求，等待最终结果。

---

## 十、客户端接入指南

### 10.1 基本原则

1. **先按特征 UUID 分流**，再按 `cmd` 码解析
2. 每个 Notify 特征维护**独立重组 buffer**
3. 仅在 `b2` 上按 `seq` 匹配请求响应
4. `a1`/`a2`/`b3` 不做请求响应匹配
5. 所有响应以 `TLV_RESULT_CODE` 为唯一结果判断来源
6. 错误文案、状态文案由小程序根据错误码/状态码本地映射

### 10.2 伪代码实现

#### Notify 重组

```javascript
const buffers = {
  a1: new Uint8Array(0),
  a2: new Uint8Array(0),
  b2: new Uint8Array(0),
  b3: new Uint8Array(0),
}

function onNotify(characteristicId, chunk) {
  const channel = mapCharacteristicToChannel(characteristicId)
  buffers[channel] = concatBytes(buffers[channel], chunk)

  while (true) {
    const frame = tryExtractFrame(buffers[channel])
    if (!frame) break

    buffers[channel] = frame.remaining

    if (!verifyCrc(frame.bytes)) {
      continue
    }

    dispatchByChannel(channel, frame.decoded)
  }
}
```

#### 通道分发

```javascript
function dispatchByChannel(channel, frame) {
  switch (channel) {
    case 'a1':
      handleContinuousPush(frame)      // CMD_CONTINUOUS_PUSH
      break
    case 'a2':
      handleRadarStatusPush(frame)     // CMD_RADAR_STATUS_PUSH
      break
    case 'b3':
      handleDeviceInfoOrStatusPush(frame) // CMD_DEVICE_INFO_PUSH
      break
    case 'b2':
      handleCommandResponse(frame)     // 命令响应
      break
  }
}
```

#### 请求响应匹配

```javascript
const pending = new Map()

function sendCommand(cmd, payload) {
  const seq = nextSeq()
  const frame = encodeFrame({ cmd, seq, payload })

  pending.set(seq, { cmd, createdAt: Date.now() })
  return writeB1(frame)
}

function handleCommandResponse(frame) {
  const req = pending.get(frame.seq)
  if (!req) return

  const resultCode = getTlvU8(frame.payload, TLV_RESULT_CODE)
  if (resultCode !== PROCESSING) {
    pending.delete(frame.seq)
  }

  routeCommandResult(req.cmd, resultCode, frame.payload)
}
```

#### 帧解析

```javascript
function tryExtractFrame(buffer) {
  // 查找 SOF1 + SOF2
  const sofIndex = findSOF(buffer)
  if (sofIndex < 0) return null

  // 需要至少 9 字节（SOF1 through CRC_L）
  const headerLen = 7  // SOF1, SOF2, VER, CMD, SEQ, LEN_H, LEN_L
  if (buffer.length < sofIndex + headerLen) return null

  const payloadLen = (buffer[sofIndex + 5] << 8) | buffer[sofIndex + 6]
  const totalLen = headerLen + payloadLen + 2  // +2 for CRC

  if (buffer.length < sofIndex + totalLen) return null

  const frameBytes = buffer.slice(sofIndex, sofIndex + totalLen)
  const remaining = buffer.slice(sofIndex + totalLen)

  return { bytes: frameBytes, remaining }
}
```

### 10.3 典型交互流程

#### 连接初始化

```
1. 连接 BLE 设备
2. 订阅 b2, b3, a1, a2 Notify
3. 等待 b3 推送设备信息（CMD_DEVICE_INFO_PUSH）
4. 发送 CMD_QUERY_STATUS 获取完整状态
5. 根据业务需要发送 CMD_START_CONTINUOUS
```

#### WiFi 配网流程

```
1. 发送 CMD_WIFI_SCAN
2. 收到 PROCESSING → 等待最终结果
3. 收到扫描结果 → 展示 WiFi 列表
4. 用户选择 WiFi 并输入密码
5. 发送 CMD_WIFI_CONFIG
6. 收到 PROCESSING → 等待最终结果
7. 收到 SUCCESS → 配网完成
8. b3 推送 WIFI_CONNECTED 状态
```

#### 雷达数据监控

```
1. 发送 CMD_START_CONTINUOUS (interval=500ms)
2. a1 持续推送 CMD_CONTINUOUS_PUSH 数据
3. a2 每 200ms 推送 CMD_RADAR_STATUS_PUSH
4. 发送 CMD_STOP_CONTINUOUS 停止
```

---

## 十一、数据解析注意事项

### 11.1 心率/呼吸率

- `TLV_HEART_RATE_X10` 和 `TLV_BREATH_RATE_X10` 均为 **uint16**，值为实际值 ×10
- 解析：`实际心率 = TLV_HEART_RATE_X10 / 10.0`
- 示例：`720` 表示 `72.0 bpm`

### 11.2 波形数据

- `TLV_HEART_WAVEFORM` 和 `TLV_BREATH_WAVEFORM` 原始值为 int8，存储时加 128 偏移
- 解析：`原始值 = TLV_HEART_WAVEFORM - 128`（还原为有符号 int8）

### 11.3 坐标数据

- `TLV_POS_X_MM`、`TLV_POS_Y_MM`、`TLV_POS_Z_MM` 为 **int16**，单位 **mm**
- 解析：`米 = 值 / 1000.0`

### 11.4 设备序列号

- `TLV_DEVICE_SN` 固定为 **uint64**
- 无 SN 时不发送此 TLV，客户端不应依赖此值

---

## 十二、版本历史

| 版本 | 日期 | 说明 |
|------|------|------|
| 1.0 | 2026-06 | 初始版本，纯 TLV 协议，移除 legacy JSON 兼容 |