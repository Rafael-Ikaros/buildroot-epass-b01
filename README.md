# B0.1 智能屏 / Bambu Lab 监控屏 SDK

基于 Allwinner F1C200s（ARM926EJ-S，64MB DDR）的 800×1280 智能屏固件。
当前主程序 `bambu_panel` 面向 **Bambu Lab A1 / A1 mini**：本地 TLS:6000 JPEG 摄像头 +
LAN MQTT 状态；X2D 目前只做纯云端状态（本地流后续接）。

- 屏幕：LCD10 800×1280，SSD2828 MIPI DSI
- 系统：Buildroot + Linux 5.4.99 + U-Boot 2020.07
- 摄像头：A1/A1 mini JPEG → libjpeg-turbo → DRM overlay plane
- 状态：LAN MQTT:8883；LAN 连续失败自动回退 Bambu 云 MQTT
- 显示：竖屏仪表盘；90/270 横屏全屏摄像头 + 右上浮窗；UI 元素单独旋转
- 交互：纯监控，默认 `keys_enable=0`，不接按键

![A1 监控界面](docs/screenshots/bambu_a1_health.png)

## 文档索引

| 文档 | 内容 |
| --- | --- |
| [B0.1_SDK_MANUAL.md](B0.1_SDK_MANUAL.md) | 板级、启动、构建、刷机、WiFi/字体/屏幕完整手册 |
| [B0.1_BAMBU_PANEL_PORT.md](B0.1_BAMBU_PANEL_PORT.md) | Bambu 面板移植、协议、配置、限制 |
| [docs/bambu_decode_bench.md](docs/bambu_decode_bench.md) | JPEG 解码上限/4K/1440p 实测 |
| [docs/x2d_local_stream_plan.md](docs/x2d_local_stream_plan.md) | X2D RTSPS:322/H.264 预研与实测顺序 |
| [docs/long_run_test.md](docs/long_run_test.md) | 24h 连续运行实测、日志摘取与判定 |
| [docs/screenshots/](docs/screenshots/) | 竖屏/横屏/启动图/云端回退截图 |
| [package/bambu_panel/src/bambulab.txt.example](package/bambu_panel/src/bambulab.txt.example) | 配置模板 |

## 构建

依赖以 Ubuntu 24.04 为基线：

```sh
sudo apt install wget unzip build-essential git bc swig libncurses-dev \
  libpython3-dev libssl-dev mtd-utils python3-distutils fakeroot
```

```sh
cd buildroot-epass
make rhodesisland_epass_defconfig   # 会覆盖 .config
make
```

产物在 `output/images/`：

| 文件 | 用途 |
| --- | --- |
| `u-boot-sunxi-with-nand-spl.bin` | U-Boot + SPL |
| `boot.itb` | DTBs + kernel |
| `rootfs_ubi.img` | rootfs（含 bambu_panel/字体/脚本） |
| `sd_image.img` | 整卡镜像（可选） |

> 如果 host 工具报 `libpython3.8.so` / `libfakeroot.so` 找不到，可从 SDK 根目录外执行：
> `cd /tmp && LD_LIBRARY_PATH=/绝对路径/buildroot-epass/output/host/lib make -C /绝对路径/buildroot-epass`。
> 这是旧 `output/host` 被搬迁后的 RPATH 问题，干净重建不会出现。

## 刷机

标准全量流程需要 FEL：

```sh
# 板子断电，按住 BOOT 上电，确认 lsusb 可见 1f3a:efe8
cd buildroot-epass
sudo python3 flash.py
```

`flash.py` 默认会清 data 分区；`/assets/bambulab.txt`、日志、状态文件会丢。要保留配置，
先备份 `/assets`，或改 `FLAG_WIPE_USERDATA`。

## 运行时布局

```
S45app（网络初始化之后）
  → nice -n 19 /usr/bin/bambu_panel
  → 找不到时回退 /root/app_720

`bambu_panel` 启动时持有 `/tmp/bambu_panel.lock` 单实例锁；重复启动会直接退出，
避免两个进程抢 DRM。
```

> 启动脚本从 `S01app` 改名为 `S45app`：必须在 `S12wifi` 加载驱动、`S40network`
> 完成 Wi-Fi/DHCP 后启动。否则 App 和 S40 会各起一个 `wpa_supplicant`，抢同一个
> 控制口，表现为 wlan0 无 IP、DRM 初始化失败。

### MTP 配置

USB 切到 MTP 后，存储名 **系统** 对应 `/assets`：

- 配置：`/assets/bambulab.txt`
- 日志：`/assets/bambulab.log`（512KB×3 轮转 `.1`~`.3`）
- 状态：`/assets/bambulab_status.txt`
- 健康自检：`/assets/bambu_health.txt`（uptime、RSS、WiFi IP/RSSI、LAN/云端、相机、帧数/错误/重连、状态/温度）
- 自动日志：`/assets/bambulab.log`，512KB×3 轮转；每 60 秒一条 `[HEALTH]`

模板见 [bambulab.txt.example](package/bambu_panel/src/bambulab.txt.example)。

常用字段：

```ini
mode=lan                 # lan / cloud / mock
wifi_ssid=Lab
wifi_password=...

printer_ip=192.168.6.240
printer_serial=03919D4A0500403
access_code=12345678
printer_model=A1
camera=1

keys_enable=0            # 0=纯监控；1=左下角调试控制条
rotation=0               # 0/90/180/270，重启生效
window_corner=tr         # 横屏浮窗：tr/tl/br/bl（观看者视角）
tls_verify=0             # 局域网自签名证书
```

### 旋转与横屏

- `rotation=0/90/180/270`：上位机写配置，重启生效；
- 竖屏 0/180：仪表盘 + 摄像头 overlay；
- 横屏 90/270：摄像头全屏 plane + 右上浮窗 plane；
- 浮窗位置由 `window_corner` 控制；浮窗走 ARGB8888 plane，像素级 alpha（背景 80%、圆角透明）；
- UI 不做整屏软件旋转；元素按方向单独旋转/重排。

横屏 90：

![横屏 90](docs/screenshots/bambu_landscape_90_argb.png)

横屏 270：

![横屏 270](docs/screenshots/bambu_landscape_270.png)

### 云端登录 / 回退

LAN MQTT 连续失败 3 次后，如果配置里有云端 token，自动切到
`cn.mqtt.bambulab.com:8883`；右下角显示 `LAN` / `云端` / `LAN失败→云端` / `离线`。

上位机登录：

```sh
# A1
python3 tools/bambu_cloud_login.py --region cn send-code <手机号或邮箱>
python3 tools/bambu_cloud_login.py --region cn login <账号> <验证码>
python3 tools/bambu_cloud_login.py --region cn \
  --state ~/.config/bambu_panel/cloud.json apply \
  --serial <A1序列号> --ip <A1局域网IP> --out bambulab.txt

# X2D 纯云端（当前仅状态）
python3 tools/bambu_cloud_login.py --region cn \
  --state ~/.config/bambu_panel/cloud-x2d.json apply \
  --serial <X2D序列号> --out bambulab.txt --cloud-only
```

`--state` 用来区分不同账号，避免覆盖 A1 的 token。

## 当前支持范围

| 机型 | 状态 |
| --- | --- |
| A1 / A1 mini | 本地 JPEG 摄像头 + LAN MQTT + 云端回退 |
| X2D | 云端状态已通；RTSPS 探测 + RTP 解包/Cedrus 探测骨架已接，H.264 解码待接 |
| X1 / P1 / H3C 等 | 当前不投入 |

已确认的硬件边界：

- F1C DEBE 只有 Y 翻转，无 90/270 层旋转；
- SSD2828 初始化没有旋转寄存器；
- Cedrus SDROT 只能旋转 NV12 视频；
- UI/JPEG 的 90/270 需要软件逐帧/逐元素处理。

## 已知限制 / 下一步

- X2D 云端摄像头是 TUTK P2P（闭源 SDK），暂不接；
- 横屏浮窗已是 ARGB8888 逐像素 alpha；
- A1/A1 mini 的 JPEG 是软件解码（F1C 无 JPEG 硬解）；
- 不播放本地视频；
- 后续优先：X2D 本地 RTSPS:322 → Cedrus H.264 → NV12 视频层；ARGB 浮窗。

## 历史说明

本 SDK 最初来自 `aodzip/buildroot-tiny200` 的电子通行证项目，后移植 B0.1 屏幕、
WiFi 吞吐调优、Bambu 面板和双方向 UI。上游 Buildroot 的通用构建说明仍保留在
根目录 `README` 中；本文件是 B0.1 产品分支的主入口。
