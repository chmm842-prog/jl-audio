# xiaozhi-esp32-server WebSocket 通信协议

本文档面向 ESP32 开发者，描述设备与 xiaozhi-esp32-server 服务器之间的 WebSocket 通信协议。

## 1. 连接建立

### WebSocket 地址获取

WebSocket 音频通信地址通过 **OTA 查询接口** 获取（参见第 7 章）。设备调用 `POST /xiaozhi/ota/` 后，响应中包含 `websocket.url` 字段，即为 WebSocket 连接地址。

**地址格式**

```
ws://<服务器IP>:<端口>/xiaozhi/v1/?device-id=<设备ID>&client-id=<客户端ID>
```

- 端口：来自 `server.websocket` 配置（如 `59310`），**非固定值**
- `device-id`：设备唯一标识（如 `AA:BB:CC:DD:EE:FF`）
- `client-id`：客户端会话ID（每次连接应生成新 UUID）

> ⚠️ **注意**：WebSocket 地址由服务器统一下发，设备不应硬编码或自行构造地址，应始终从 OTA 响应中获取。

### 连接流程

```
ESP32  ──TCP三次握手──►  服务器
ESP32  ──WebSocket握手──►  服务器
ESP32  ──hello 消息──►   服务器
ESP32  ◄── hello 响应 ──  服务器
```

## 2. 消息类型总览

| 方向 | type | 说明 |
|------|------|------|
| 设备→服务器 | `hello` | 连接握手 |
| 设备→服务器 | `listen` | 切换录音状态（start/stop/detect） |
| 设备→服务器 | `audio` | Opus 音频帧（二进制） |
| 设备→服务器 | `abort` | 打断当前对话 |
| 设备→服务器 | `ping` | 心跳保活 |
| 设备→服务器 | `iot` | 设备工具注册 / 状态上报 |
| 服务器→设备 | `hello` | 握手响应 |
| 服务器→设备 | `stt` | ASR 识别结果文本 |
| 服务器→设备 | `llm` | LLM 回复文本（可能只有表情） |
| 服务器→设备 | `tts` | TTS 状态通知 |
| 服务器→设备 | `audio` | TTS 合成音频帧（Opus 二进制） |
| 服务器→设备 | `iot` | IoT 设备控制命令 |

---

## 3. 设备 → 服务器消息

### 3.1 hello（连接握手）

设备连接后**必须首先发送** hello 消息，服务器据此返回音频参数并完成认证。

**发送时机**：WebSocket 连接建立后立即发送

```json
{
  "type": "hello",
  "device_id": "esp32-device-001",
  "device_name": "ESP32 Device",
  "device_mac": "AA:BB:CC:DD:EE:FF",
  "token": "",
  "audio_params": {
    "format": "opus",
    "sample_rate": 16000,
    "channels": 1,
    "frame_duration": 60
  },
  "features": {
    "mcp": false
  }
}
```

| 字段 | 类型 | 必填 | 说明 |
|------|------|------|------|
| `type` | string | ✅ | 固定为 `"hello"` |
| `device_id` | string | ✅ | 设备唯一标识（可与 device_mac 相同） |
| `device_name` | string | | 设备名称 |
| `device_mac` | string | | 设备 MAC 地址 |
| `token` | string | | 认证令牌（空则匿名） |
| `audio_params.format` | string | ✅ | 音频格式，固定为 `"opus"` |
| `audio_params.sample_rate` | int | ✅ | 采样率，固定为 `16000` |
| `audio_params.channels` | int | ✅ | 声道数，固定为 `1`（单声道） |
| `audio_params.frame_duration` | int | ✅ | 帧时长，固定为 `60`（毫秒） |
| `features.mcp` | bool | | 是否启用 MCP，固定为 `false` |

**服务器响应**：

```json
{
  "type": "hello",
  "session_id": "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx",
  "code": 0,
  "audio_params": {
    "format": "opus",
    "sample_rate": 16000,
    "channels": 1,
    "frame_duration": 60
  }
}
```

> 服务器通过 `hello` 响应的 `session_id` 来标识本次会话，后续所有消息都应携带此 ID。

---

### 3.2 listen（录音状态切换）

通知服务器开始或停止录音、切换 VAD 检测模式。

**发送时机**：用户按下录音键（start）、松开录音键（stop）、或 VAD 检测到语音活动（detect）。

```json
// 开始录音（设备从播放切换到录音）
{"type": "listen", "state": "start"}

// 停止录音（触发 ASR 识别）
{"type": "listen", "state": "stop"}

// 停止录音（触发 ASR 识别）—— 手动模式
{"type": "listen", "state": "stop", "mode": "manual"}

// VAD 检测到语音活动（自动模式）
{"type": "listen", "state": "detect", "text": "识别到的文字"}
```

| 字段 | 类型 | 说明 |
|------|------|------|
| `type` | string | 固定为 `"listen"` |
| `state` | string | `start` 开始 / `stop` 停止 / `detect` 语音检测 |
| `mode` | string | 可选，`manual`（绕过 VAD）或省略（自动模式） |
| `text` | string | `detect` 模式下，VAD 检测到的文字 |

**自动模式（默认）**：设备只发送 `audio` 帧，由服务器 VAD 决定何时触发 ASR。

**手动模式（`mode: "manual"`）**：设备通过 `listen stop` 显式告知服务器停止录音并触发 ASR 识别。适用于 ESP32 自行做 VAD 检测的场景。

---

### 3.3 audio（Opus 音频帧）

发送 Opus 编码的音频帧给服务器。音频必须满足 hello 中声明的参数：**16000Hz、单声道、Opus 编码、每帧 60ms**。

**发送时机**：设备在录音状态下，持续发送音频帧

> **注意**：`audio` 是二进制帧（WebSocket binary message），不是 JSON 文本消息。每个音频帧直接以字节流发送，无需包装 JSON。

```
二进制帧结构（每帧）:
┌─────────────────────────────────────┐
│  Opus 音频数据（可变长度）           │
└─────────────────────────────────────┘
```

**帧大小计算**：
- 采样率：16000 Hz
- 每帧时长：60 ms
- 每帧采样数：16000 × 60 / 1000 = 960 samples
- 编码后字节数：取决于 Opus 压缩率（通常 40~80 bytes/帧）

**发送间隔**：每 60ms 发送一帧（建议在帧间隙留少量余量，如 30~55ms），以维持稳定的实时音频流。

---

### 3.4 abort（打断对话）

通知服务器打断当前正在进行的 TTS 播报和 LLM 生成。

**发送时机**：用户主动打断（如按下停止键）

```json
{"type": "abort"}
```

服务器收到后：
1. 停止 TTS 音频流
2. 丢弃 LLM 待发送内容
3. 重置所有会话状态
4. 返回 `{"type": "tts", "state": "stop", "session_id": "..."}`

---

### 3.5 ping（心跳保活）

保持 WebSocket 连接活跃。服务器默认不启用心跳，此消息可选。

**发送时机**：连接空闲时定期发送（建议每 30 秒）

```json
{"type": "ping"}
```

服务器可能响应：

```json
{"type": "pong", "timestamp": "2026-05-06 12:00:00"}
```

> 仅当服务器配置 `enable_websocket_ping: true` 时才需要发送。

---

### 3.6 iot（设备工具注册）

ESP32 连接服务器后，发送 `iot` 消息注册设备工具（如灯）。LLM 会根据用户语音意图自动调用对应工具。

**发送时机**：完成 hello 握手后尽早注册；设备状态变化时主动上报。

```json
// 注册灯设备工具
{
  "type": "iot",
  "descriptors": [
    {
      "name": "light",
      "description": "智能灯光设备",
      "properties": {
        "power": {"description": "电源状态", "type": "boolean"},
        "brightness": {"description": "亮度值(0-100)", "type": "number"}
      },
      "methods": {
        "turn_on": {"description": "打开灯光"},
        "turn_off": {"description": "关闭灯光"},
        "brightness_up": {"description": "增加亮度"},
        "brightness_down": {"description": "降低亮度"},
        "brightness_value": {
          "description": "设置亮度",
          "parameters": {
            "value": {"type": "integer", "description": "亮度值(1-100)"}
          }
        }
      }
    }
  ]
}

// 上报设备当前状态
{
  "type": "iot",
  "states": [
    {
      "name": "light",
      "state": {"power": true, "brightness": 80}
    }
  ]
}
```

**注册后 LLM 可用的工具名**（自动生成）：

| 工具名 | 说明 |
|--------|------|
| `get_light_power` | 查询灯电源状态 |
| `get_light_brightness` | 查询灯亮度 |
| `light_turn_on` | 开灯 |
| `light_turn_off` | 关灯 |
| `light_brightness_up` | 增亮 |
| `light_brightness_down` | 降亮 |
| `light_brightness_value` | 设置亮度 |

**服务器调用工具时推送 IoT 命令**：

LLM 识别到用户意图后，服务器通过 `iot` 消息下发控制命令。命令中 `parameters` 包含 LLM 生成的 `response_success`（成功时的回复语）和 `response_failure`（失败时的回复语）。

```json
// 开灯命令
{
  "type": "iot",
  "commands": [
    {
      "name": "light",
      "method": "turn_on",
      "parameters": {
        "response_success": "好嘞，灯已经帮你打开咯~",
        "response_failure": "糟糕，开灯操作失败啦，再试一次好不好？"
      }
    }
  ]
}

// 设置亮度命令
{
  "type": "iot",
  "commands": [
    {
      "name": "light",
      "method": "brightness_value",
      "parameters": {
        "value": 60,
        "response_success": "亮度已调整为60%",
        "response_failure": "亮度调整失败"
      }
    }
  ]
}
```

ESP32 收到后执行对应操作，然后**必须上报最新状态**：

```json
{
  "type": "iot",
  "states": [{"name": "light", "state": {"power": true, "brightness": 60}}]
}
```

> **注意**：`response_success` 和 `response_failure` 由 LLM 自动生成，ESP32 无需关心其内容，只需在操作成功/失败后将对应文本返回给服务器即可。服务器会将其作为工具执行结果反馈给 LLM，LLM 再据此生成 TTS 语音回复。

---

## 4. 服务器 → 设备消息

### 4.1 hello（握手响应）

服务器对设备 hello 的响应，设备应从中获取 `session_id`。

```json
{
  "type": "hello",
  "session_id": "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx",
  "code": 0,
  "audio_params": {
    "format": "opus",
    "sample_rate": 16000,
    "channels": 1,
    "frame_duration": 60
  }
}
```

---

### 4.2 stt（ASR 识别结果）

服务器完成 ASR 识别后，将识别文本通过 `stt` 消息推送给设备。

```json
{
  "type": "stt",
  "text": "今天天气怎么样",
  "session_id": "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx"
}
```

**发送时机**：
- 用户说话结束（VAD 检测或手动 stop）后
- 服务器完成 ASR 识别时
- `text` 字段可能为空（未识别到有效语音）

---

### 4.3 llm（LLM 回复文本）

服务器将 LLM 生成的非音频文本（如表情符号、纯文字回复）推送给设备。

```json
{
  "type": "llm",
  "text": "🙂",
  "session_id": "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx"
}
```

> 通常 LLM 的文本回复为空（只有表情），实际语音内容通过 `tts` 消息的 `audio` 帧传输。

---

### 4.4 tts（TTS 状态通知）

服务器推送 TTS 播报状态。

```json
// TTS 开始播报
{"type": "tts", "state": "start", "session_id": "..."}

// 新的句子开始
{"type": "tts", "state": "sentence_start", "text": "今天天气不错", "session_id": "..."}

// 句子结束
{"type": "tts", "state": "sentence_end", "text": "今天天气不错", "session_id": "..."}

// TTS 播报结束
{"type": "tts", "state": "stop", "session_id": "..."}
```

| state | 说明 |
|-------|------|
| `start` | TTS 开始播报（设备可开始播放后续音频帧） |
| `sentence_start` | 新句子开始，携带句子文本 |
| `sentence_end` | 句子结束 |
| `stop` | 所有 TTS 音频发送完毕，设备应停止播放 |

---

### 4.5 audio（TTS 音频帧）

服务器通过 `audio` 二进制帧推送 Opus 编码的 TTS 音频。

**帧结构**：与设备发送的 audio 帧格式一致（16000Hz、60ms、Opus），设备收到后直接解码并播放。

```
二进制帧（WebSocket binary message）:
┌─────────────────────────────────────┐
│  Opus 音频数据（可变长度）           │
└─────────────────────────────────────┘
```

**播放流程**：

```
tts/start
  ↓
tts/sentence_start + audio/audio_frames...
  ↓
tts/sentence_end
  ↓
...（下一个句子）
  ↓
tts/stop
```

---

### 4.6 iot（IoT 设备控制命令）

当 LLM 识别到用户意图需要控制 IoT 设备时，服务器通过 `iot` 消息下发控制命令。

```json
{
  "type": "iot",
  "commands": [
    {
      "name": "light",
      "method": "turn_on",
      "parameters": {
        "response_success": "好嘞，灯已经帮你打开咯~",
        "response_failure": "糟糕，开灯操作失败啦"
      }
    }
  ]
}
```

| 字段 | 类型 | 说明 |
|------|------|------|
| `type` | string | 固定为 `"iot"` |
| `commands` | array | 命令列表（通常只有一条） |
| `commands[].name` | string | 设备名称（与注册时的 `name` 一致） |
| `commands[].method` | string | 方法名（与注册时的 `methods` key 一致） |
| `commands[].parameters` | object | 方法参数，包含 LLM 生成的 `response_success` 和 `response_failure` |

**发送时机**：LLM 完成 function calling 决策后，服务器将工具调用转换为 IoT 命令下发。

**设备处理流程**：

```
收到 iot 命令
  ↓
解析 commands[0].name → 确定目标设备
解析 commands[0].method → 确定执行方法
解析 commands[0].parameters → 获取参数
  ↓
执行硬件操作（GPIO/PWM 等）
  ↓
上报最新状态（iot + states）
```

**设备必须回复**：执行完成后，通过 `iot` + `states` 上报设备最新状态（参考 3.6 节）。

---

## 5. 典型对话流程

### 自动模式（服务器 VAD）

```
设备                              服务器
  │                                  │
  │  hello + audio_params            │
  ├────────────────────────────────► │
  │◄──────── hello + session_id      │
  │                                  │
  │  listen/state=start              │
  ├────────────────────────────────► │
  │                                  │
  │  audio (Opus帧，持续)            │
  ├────────────────────────────────► │──► VAD 检测
  │                                  │◄── 语音结束
  │◄───────────────────────── stt   │    ASR 识别
  │◄───────────────────────── llm   │    LLM 生成
  │◄────────── tts/start             │
  │◄────────── tts/sentence_start   │
  │◄────────── audio (Opus帧)       │◄── TTS 合成
  │◄────────── tts/sentence_end     │
  │◄────────── tts/stop             │
  │                                  │
```

### 手动模式（ESP32 本地 VAD）

```
设备                              服务器
  │                                  │
  │  hello + audio_params            │
  ├────────────────────────────────► │
  │◄──────── hello + session_id      │
  │                                  │
  │  listen/state=start             │
  │  listen/mode=manual              │
  ├────────────────────────────────► │
  │  audio (Opus帧，持续)            │
  ├────────────────────────────────► │◄── ASR 接收
  │                                  │
  │  listen/state=stop               │
  ├────────────────────────────────► │
  │◄───────────────────────── stt   │
  │◄────────── tts/start             │
  │◄────────── audio (Opus帧)        │
  │◄────────── tts/stop             │
  │                                  │
```

### IoT 设备控制流程（如开关灯）

```
设备                              服务器
  │                                  │
  │  hello + audio_params            │
  ├────────────────────────────────► │
  │◄──────── hello + session_id      │
  │                                  │
  │  iot (注册灯设备工具)            │
  ├────────────────────────────────► │──► 注册工具到 LLM
  │  iot (上报初始状态)              │
  ├────────────────────────────────► │
  │                                  │
  │  listen/state=start              │
  ├────────────────────────────────► │
  │  audio (Opus帧，持续)            │
  ├────────────────────────────────► │──► VAD → ASR
  │                                  │◄── 识别: "开灯"
  │◄───────────────────────── stt   │
  │                                  │──► LLM function calling
  │◄────────────────── iot (命令)   │◄── 调用 light_turn_on
  │                                  │
  │  执行硬件操作（开灯）            │
  │  iot (上报新状态)                │
  ├────────────────────────────────► │──► 工具结果反馈 LLM
  │                                  │◄── LLM 生成回复
  │◄────────── tts/start             │
  │◄────────── audio (Opus帧)       │◄── TTS: "灯已打开"
  │◄────────── tts/stop             │
  │                                  │
```

---

## 6. ESP32 实现要点

### 6.1 Opus 编解码

服务器音频格式为 **Opus**，ESP32 需要集成 Opus 编解码库：

- **发送（录音）**：PCM → Opus 编码 → 发送 binary 帧
- **接收（播放）**：接收 binary 帧 → Opus 解码 → PCM → I2S 播放

推荐采样率：**16000 Hz**，每帧 **960 samples**（60ms）。

### 6.2 WebSocket 连接

- 连接时在 URL 中携带 `device-id` 和 `client-id` 参数
- 首次连接必须在发送任何音频帧之前完成 hello 握手
- 建议实现自动重连机制（连接断开后等待 3~5 秒重试）

### 6.3 音频帧发送

- 发送间隔：**60ms 一帧**
- 建议使用_ring buffer_缓存音频，防止网络抖动造成音频断续
- 设备在录音开始后应立即开始发送，不要等待积累多帧后再发

### 6.4 二进制帧 vs JSON

| 消息类型 | 格式 | 说明 |
|----------|------|------|
| `hello` | JSON 文本 | 握手消息 |
| `listen` | JSON 文本 | 状态切换 |
| `audio` | **二进制** | Opus 音频帧 |
| `abort` | JSON 文本 | 打断 |
| `iot` | JSON 文本 | 设备注册/状态/命令 |
| `stt` | JSON 文本 | 识别结果 |
| `llm` | JSON 文本 | LLM 回复 |
| `tts` | JSON 文本 + 二进制 | 状态 + 音频帧 |

> WebSocket 消息的文本/二进制区分由服务器根据消息内容自动判断，设备无需特别处理。

### 6.5 session_id 管理

每次连接服务器会分配新的 `session_id`，设备应：
1. 从 `hello` 响应中提取并保存
2. 后续所有消息携带此 ID
3. 连接断开后重新连接会得到新的 session_id

### 6.6 错误处理

| code | 含义 | 处理建议 |
|------|------|----------|
| `0` | 成功 | 继续 |
| `10001` | 认证失败 | 检查 token |
| `10002` | 设备未注册 | 检查 device_id |
| `10114` | ASR 超时 | 重新发送音频 |
| `10160` | ASR 连接超时 | 检查网络 |

### 6.7 IoT 设备工具

ESP32 可在 hello 握手后通过 `iot` 消息注册设备工具（参考 3.6 节）。注册后 LLM 会自动识别语音意图并通过 `iot` 命令消息调用工具，设备收到后执行操作并通过 `iot` + `states` 上报最新状态。

完整示例参考 [test_esp32_light.py](file:///d:/xiaozhi-esp32-server-0.9.3/tests/test_esp32_light.py)。

---

## 7. 完整消息示例

### 完整对话序列（普通对话）

```json
// 1. 设备发送 hello
{"type": "hello", "device_id": "esp32-001", "device_name": "ESP32", "device_mac": "AA:BB:CC:DD:EE:FF", "token": "", "audio_params": {"format": "opus", "sample_rate": 16000, "channels": 1, "frame_duration": 60}, "features": {"mcp": false}}

// 2. 服务器响应 hello
{"type": "hello", "session_id": "abc123", "code": 0, "audio_params": {"format": "opus", "sample_rate": 16000, "channels": 1, "frame_duration": 60}}

// 3. 设备开始录音
{"type": "listen", "state": "start"}

// 4. 设备发送音频帧（二进制，60ms/帧）
[binary Opus data]
[binary Opus data]
...

// 5. 设备停止录音
{"type": "listen", "state": "stop"}

// 6. 服务器返回识别结果
{"type": "stt", "text": "今天天气怎么样", "session_id": "abc123"}

// 7. 服务器开始 TTS
{"type": "tts", "state": "start", "session_id": "abc123"}

// 8. 服务器发送 TTS 音频帧（二进制）
[binary Opus data]
[binary Opus data]
...

// 9. 服务器结束 TTS
{"type": "tts", "state": "stop", "session_id": "abc123"}

// 10. 设备可打断
{"type": "abort"}
// 服务器响应停止
{"type": "tts", "state": "stop", "session_id": "abc123"}
```

### 完整对话序列（IoT 设备控制：开灯）

```json
// 1. 设备发送 hello
{"type": "hello", "device_id": "esp32-light-001", "device_name": "ESP32 Light", "device_mac": "AA:BB:CC:DD:EE:FF", "token": "", "audio_params": {"format": "opus", "sample_rate": 16000, "channels": 1, "frame_duration": 60}, "features": {"mcp": false}}

// 2. 服务器响应 hello
{"type": "hello", "session_id": "abc456", "code": 0, "audio_params": {"format": "opus", "sample_rate": 16000, "channels": 1, "frame_duration": 60}}

// 3. 设备注册灯设备工具
{"type": "iot", "descriptors": [{"name": "light", "description": "智能灯光设备", "properties": {"power": {"description": "电源状态", "type": "boolean"}, "brightness": {"description": "亮度值(0-100)", "type": "number"}}, "methods": {"turn_on": {"description": "打开灯光"}, "turn_off": {"description": "关闭灯光"}, "brightness_up": {"description": "增加亮度"}, "brightness_down": {"description": "降低亮度"}, "brightness_value": {"description": "设置亮度", "parameters": {"value": {"type": "integer", "description": "亮度值(1-100)"}}}}}]}

// 4. 设备上报初始状态
{"type": "iot", "states": [{"name": "light", "state": {"power": false, "brightness": 0}}]}

// 5. 设备开始录音
{"type": "listen", "state": "start"}

// 6. 设备发送音频帧（二进制，60ms/帧）
[binary Opus data]
...

// 7. 设备停止录音
{"type": "listen", "state": "stop"}

// 8. 服务器返回识别结果
{"type": "stt", "text": "开灯", "session_id": "abc456"}

// 9. 服务器下发 IoT 控制命令（LLM 调用了 light_turn_on）
{"type": "iot", "commands": [{"name": "light", "method": "turn_on", "parameters": {"response_success": "好嘞，灯已经帮你打开咯~", "response_failure": "糟糕，开灯操作失败啦"}}]}

// 10. 设备执行后上报新状态
{"type": "iot", "states": [{"name": "light", "state": {"power": true, "brightness": 80}}]}

// 11. 服务器开始 TTS（LLM 根据工具结果生成回复）
{"type": "tts", "state": "start", "session_id": "abc456"}

// 12. 服务器发送 TTS 音频帧（二进制）
[binary Opus data]
...

// 13. 服务器结束 TTS
{"type": "tts", "state": "stop", "session_id": "abc456"}
```

---

## 7. OTA 固件升级与地址发现

xiaozhi-esp32-server 支持 ESP32 设备通过 HTTP 接口查询是否有新固件可用，**同时此接口也是设备获取 WebSocket 音频通信地址的主要方式**。

> ⚠️ **重要**：设备启动后，应首先调用 OTA 接口获取两项关键配置：
> 1. **固件信息**（是否有更新）
> 2. **WebSocket 音频通信地址**（用于后续语音对话）

### 7.1 OTA 查询接口（同时返回 WebSocket 地址）

设备启动时或定期轮询向服务器查询是否有新固件可用。

**接口地址**

```
http://voice.lmhrt.cn/xiaozhi/ota/
```

> 地址由配置文件中的 `server.vision_explain` 参数派生，将 `/mcp/vision/explain` 替换为 `/xiaozhi/ota/`。例如 `vision_explain: http://voice.lmhrt.cn/mcp/vision/explain` 对应 OTA 地址为 `http://voice.lmhrt.cn/xiaozhi/ota/`。

**请求方法**: `POST`（固件查询）、`GET`（接口测试，仅返回文本信息）

**请求头**

| 字段 | 类型 | 必填 | 说明 |
|------|------|------|------|
| `device-id` | string | ✅ | 设备唯一标识（如 `AA:BB:CC:DD:EE:FF`） |
| `client-id` | string | ✅ | 客户端会话ID（UUID格式） |
| `device-model` | string | | 设备型号（优先从header获取，否则从body解析） |
| `device-version` | string | | 当前固件版本（优先从header获取，否则从body解析） |

**请求体** (JSON)

```json
{
  "board": {
    "type": "bread-compact-wifi"
  },
  "application": {
    "version": "1.6.5"
  }
}
```

| 字段 | 类型 | 说明 |
|------|------|------|
| `board.type` | string | 设备型号 |
| `application.version` | string | 当前固件版本号 |

**响应** (JSON)

```json
{
  "server_time": {
    "timestamp": 1747801234567,
    "timezone_offset": 480
  },
  "firmware": {
    "version": "1.6.6",
    "url": "http://voice.lmhrt.cn/xiaozhi/ota/download/bread-compact-wifi_1.6.6.bin"
  },
  "websocket": {
    "url": "ws://voice.lmhrt.cn:59310/xiaozhi/v1/",
    "token": ""
  }
}
```

| 字段 | 类型 | 说明 |
|------|------|------|
| `server_time.timestamp` | int | 服务器时间戳（毫秒） |
| `server_time.timezone_offset` | int | 时区偏移（分钟，如 `480` 表示 UTC+8） |
| `firmware.version` | string | 最新固件版本号（与当前版本相同表示已是最新） |
| `firmware.url` | string | 固件下载URL（为空表示无需更新） |
| `websocket.url` | string | WebSocket 连接地址 |
| `websocket.token` | string | 认证令牌（可选） |

**响应示例：无更新时**

```json
{
  "server_time": {
    "timestamp": 1747801234567,
    "timezone_offset": 480
  },
  "firmware": {
    "version": "1.6.5",
    "url": ""
  },
  "websocket": {
    "url": "ws://voice.lmhrt.cn:59310/xiaozhi/v1/",
    "token": ""
  }
}
```

### 7.2 固件下载接口

当 `firmware.url` 不为空时，设备应下载该 URL 对应的固件文件。

**接口地址**

```
http://voice.lmhrt.cn/xiaozhi/ota/download/<固件文件名>
```

> 与 OTA 查询接口同源，将 `/xiaozhi/ota/` 替换为 `/xiaozhi/ota/download/`。

**请求方法**: `GET`

**固件文件名格式**

```
{设备型号}_{版本号}.bin
```

**命名规则**

| 部分 | 说明 | 示例 |
|------|------|------|
| 设备型号 | 设备的型号名称 | `bread-compact-wifi`、`lichuang-dev` |
| 版本号 | 固件版本，以数字开头 | `1.6.6`、`2.0.0` |

**下载示例**

```
http://voice.lmhrt.cn/xiaozhi/ota/download/bread-compact-wifi_1.6.6.bin
```

### 7.3 OTA 版本判断逻辑

服务器按以下规则判断是否需要更新：

1. 固件文件名必须符合 `{型号}_{版本}.bin` 格式
2. 服务器会比较请求中的 `device-version` 与 `data/bin/` 目录下同型号固件的版本号
3. 版本比较采用语义版本规则，选取最高版本与当前版本比较
4. 只有当服务器上的版本 **高于** 设备当前版本时，才会下发下载 URL

### 7.4 固件文件存放位置

```
xiaozhi-server/
└── data/
    └── bin/
        ├── bread-compact-wifi_1.6.6.bin
        ├── bread-compact-wifi_1.6.5.bin
        └── lichuang-dev_2.0.0.bin
```

> **注意**：升级的 bin 文件是 `xiaozhi.bin`（OTA 固件），不是全量固件文件 `merged-binary.bin`。

### 7.5 OTA 完整流程

```
ESP32                              xiaozhi-server                    data/bin/
  │                                      │                                │
  │  POST /xiaozhi/ota/                 │                                │
  │  device-id: AA:BB:CC:DD:EE:FF       │                                │
  │  device-model: bread-compact-wifi    │                                │
  │  device-version: 1.6.5               │                                │
  │  body: {board:{type:...}, application:{version:...}}                  │
  ├──────────────────────────────────►  │                                │
  │                                      │ 查找同型号固件                  │
  │                                      │──────────────────────────────►   │
  │                                      │                                │
  │                                      │ 比较版本: 1.6.6 > 1.6.5        │
  │                                      │                                │
  │  Response: firmware.url = ...        │                                │
  │  {firmware:{version:1.6.6, url:...}}│                                │
  │◄───────────────────────────────────┤                                │
  │                                      │                                │
  │  GET /xiaozhi/ota/download/         │                                │
  │       bread-compact-wifi_1.6.6.bin   │                                │
  ├──────────────────────────────────►  │                                │
  │                                      │ 读取文件并返回                  │
  │                                      │◄──────────────────────────────  │
  │                                      │                                │
  │  [下载固件并刷写]                     │                                │
  │                                      │                                │
```

### 7.6 服务器配置

在 `data/.config.yaml` 中配置以下参数：

```yaml
server:
  # WebSocket 地址（设备连接地址，从 OTA 响应中下发）
  websocket: ws://voice.lmhrt.cn:59310/xiaozhi/v1/

  # OTA 固件下载地址前缀（必填，OTA 地址由此派生）
  # 将 /mcp/vision/explain 替换为 /xiaozhi/ota/ 即为 OTA 查询地址
  vision_explain: http://voice.lmhrt.cn/mcp/vision/explain

  # OTA 固件缓存时间（秒），默认30
  firmware_cache_ttl: 30
```

### 7.7 OTA 状态码

| code | 含义 | 说明 |
|------|------|------|
| `0` | 成功 | 正常响应 |
| 无 | 请求错误 | 返回 `{"success": false, "message": "request error."}` |
