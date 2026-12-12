# X2D 本地流预研（RTSPS:322 / H.264）

状态：**RTSPS 探测、RTP/H.264 解包、Cedrus 能力探测已实现；H.264 解码主循环未接**。
当前没有局域网 X2D；板到开发机的 TCP 受 AP 隔离限制，未做板端真机探测。

## 1. 已确认的协议

| 路径 | 协议 | 说明 |
| --- | --- | --- |
| 本地相机 | **RTSPS:322 / H.264** | 需在 X2D 触屏开启 **Settings → Network → Liveview**；否则 322 不提供流 |
| 本地回退 | TCP:6000 LVL_Local | 闭源 `libBambuSource.so`，x86_64 only，F1C 不接 |
| 云端相机 | TUTK P2P | 闭源 SDK，无直接 RTSP/HTTP 地址；当前不接 |

参考（仅协议参考，AGPL/GPL，不拷代码）：

- [beambam](https://github.com/tribixbite/beambam) — X2D 本地 RTSPS/ffmpeg、Liveview 检查
- [open-bamboo-networking](https://github.com/ClusterM/open-bamboo-networking) — port 6000/TUTK 研究
- [bambu-lab-cloud-api](https://github.com/coelacant1/bambu-lab-cloud-api) — TUTK ttcode 接口

## 2. F1C 侧管线

```text
RTSPS/TCP 322
  → RTSP DESCRIBE/SETUP/PLAY + RTP/AVP 解包
  → H.264 Annex-B access unit
  → Cedrus /dev/video0 V4L2 M2M 解码（NV12）
  → SDROT /dev/video1 NV12 90/270
  → DEBE overlay NV12
```

关键约束：

- F1C200s 单核，720p30 H.264 解码 + 800×1280 面板；需要确认 Cedrus 实际余量；
- DEBE 只能 Y 翻转，90/270 必须走 SDROT；
- UI/JPEG 仍需软件旋转；
- RTSPS 证书是打印机自签，面板侧 `tls_verify=0` 或固定证书；
- 无本地按键，失败时只显示状态，不发控制命令。

## 3. 配置骨架

```ini
printer_model=X2D
camera=1
camera_protocol=rtsp
rtsp_url=                 # 留空时按 IP/access_code 推导
```

预留推导：

```text
rtsps://bblp:<access_code>@<printer_ip>:322/streaming/live/1
```

当前代码行为：`printer_model=X2D` 且 `camera=1` 时启动一个**轻量探测线程**：

1. 按 `rtsp_url` 或 `rtsps://bblp:<code>@<ip>:322/streaming/live/1` 连接；
2. 发 OPTIONS + DESCRIBE，检查 SDP 是否 H.264；
3. 成功显示“RTSPS 已连通（待 H.264 解码）”，失败显示“RTSPS 不可用”；
4. 不启动 JPEG、不消费视频、不做假画面。

已加入：

- `h264_rtp.c`：RTP 头解析、单 NAL/STAP-A/FU-A → Annex-B NAL；
- `cedrus_dec.c`：`/dev/video0` V4L2 M2M 能力探测，要求 H.264 + NV12；
- `tools/h264_rtp_test.c`：本机单测（单 NAL/STAP-A/FU-A 全过）。

已验证：本机假 RTSPS（自签证书）返回 200 + H.264 SDP，`bambu_rtsp_probe()` 返回 0。

## 4. 本地优先 / 云端回退

```text
LAN MQTT (8883) ──成功──> 本地状态 + 本地 RTSPS 尝试
        │
        └─连续失败 3 次─> 云端 MQTT (cn.mqtt.bambulab.com:8883)
                         └─仅状态，不做 TUTK 云相机
```

- 本地相机失败：状态显示“X2D 本地流不可用”，不挡状态/温度；
- 云端只回退 **状态**，不伪装成视频；
- 上位机/触屏开启 Liveview 是本地流的硬前提。

## 5. 有设备后的实测顺序

1. X2D 触屏开启 LAN Only + Liveview；
2. PC 上验证：

```bash
ffplay -rtsp_transport tcp -tls_verify 0 \
  "rtsps://bblp:<code>@<x2d-ip>:322/streaming/live/1"
```

3. 抓 RTP 包确认 H.264 profile/分辨率/关键帧间隔；
4. 用 `v4l2-ctl`/Cedrus 单独跑解码，测 720p30 的 CPU/内存；
5. 接 SDROT → NV12 overlay，先全屏，再做浮窗；
6. 最后接 `camera_protocol=rtsp` 状态机和失败回退。

## 6. 暂不做

- TUTK 云端相机（闭源、无 F1C SDK）；
- TCP:6000 LVL_Local（闭源、x86_64）；
- X1/P1/H3C 的 RTSP（当前产品范围只 A1/A1mini + X2D）。
