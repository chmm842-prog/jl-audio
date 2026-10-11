# MQTT TCP 转发配置总结

## 背景

`mqtt.lmhrt.cn` 的 EMQX 运行在 Docker 容器中（IP: `172.19.0.2`），之前的 nginx 使用 HTTP `proxy_pass` 代理 MQTT 协议（返回 400 错误），需要用 nginx **stream 模块**进行 TCP 层转发。

---

## 修改流程

### 1. 确认 nginx 支持 stream 模块

```bash
nginx -V 2>&1 | grep stream
```

输出应包含 `--with-stream`。

### 2. 创建 TCP 转发配置文件

```bash
cat > /www/server/panel/vhost/nginx/tcp/emqx_11883.conf << 'EOF'
server {
    listen 11883;
    proxy_pass 172.19.0.2:1883;
    proxy_connect_timeout 60s;
    proxy_timeout 600s;
}
EOF
```

### 3. 释放端口冲突

旧的 HTTP 配置也占用了 11883 端口，需要禁用：

```bash
mv /www/server/panel/vhost/nginx/mqtt.lmhrt.cn_11883.conf /www/server/panel/vhost/nginx/mqtt.lmhrt.cn_11883.conf.bak
```

### 4. 强制杀掉旧 nginx 进程

```bash
killall -9 nginx
```

### 5. 重启 nginx

```bash
nginx -t              # 测试配置
systemctl restart nginx  # 重启
systemctl status nginx.service  # 确认运行
```

### 6. 验证连接

```bash
# 测试 TCP 连接
tnc mqtt.lmhrt.cn -Port 11883

# 用 Python MQTT 客户端测试
python test_mqtt_11883.py
```

---

## 关键配置说明

### nginx 主配置 (`/www/server/nginx/conf/nginx.conf`)

原有的 `stream` 块（已存在，无需修改）：

```nginx
stream {
    log_format tcp_format '$time_local|$remote_addr|$protocol|$status|$bytes_sent|$bytes_received|$session_time|$upstream_addr|$upstream_bytes_sent|$upstream_bytes_received|$upstream_connect_time';
    access_log /www/wwwlogs/tcp-access.log tcp_format;
    error_log /www/wwwlogs/tcp-error.log;
    include /www/server/panel/vhost/nginx/tcp/*.conf;  # 自动加载 TCP 配置
}
```

### TCP 转发配置 (`/www/server/panel/vhost/nginx/tcp/emqx_11883.conf`)

```nginx
server {
    listen 11883;
    proxy_pass 172.19.0.2:1883;       # 转发到 Docker 容器
    proxy_connect_timeout 60s;
    proxy_timeout 600s;
}
```

---

## 对比：HTTP 代理 vs TCP 代理

| 方式 | nginx 模块 | 适用协议 | 结果 |
|------|-----------|---------|------|
| `proxy_pass http://...` | HTTP | HTTP/WebSocket | ❌ MQTT 返回 400 |
| `stream { proxy_pass ... }` | stream | TCP | ✅ 正常转发 |

---

## EMQX 认证配置

| 参数 | 值 |
|------|-----|
| 加密方式 | plain |
| 用户名 | `58e6c55aedb0` (MAC 去冒号) |
| 密码 | `782538d7063bcb6d3fa352a5917a4d99` (MD5 哈希值) |

密码计算方式：
```
Password = MD5(productSecret + clientId)
         = MD5("2e7957febfcb48b08a1c69b8deb56738" + "dEkr5BkkXTFZFBdR_58e6c55aedb0_radar_1.0")
         = "782538d7063bcb6d3fa352a5917a4d99"
```
