# B0.1 连续运行实测

目标：连续挂机 ≥24h，验证 A1 预览/MQTT/日志/内存不劣化。测试前先刷最新镜像。

## 1. 准备

1. 配置好 A1 的 LAN、`camera=1`、`rotation` 和目标方向；
2. 清空旧日志，避免摘要把历史启动算进去：

```sh
# 串口或 adb
rm -f /assets/bambulab.log /assets/bambulab.log.1 \
      /assets/bambulab.log.2 /assets/bambulab.log.3
sync
```

3. 重启一次，确认：

```sh
tail -5 /assets/bambulab.log
cat /assets/bambu_health.txt
```

应看到一次 `Bambu 面板启动`，健康文件里 `cam_frames` 在增长。

## 2. 挂机

保持供电和 WiFi，正常使用打印机；不要反复重启板子。日志会自动轮转：

- `/assets/bambulab.log`（当前）
- `.1`、`.2`、`.3`（512KB 一档）
- 每 60 秒一条 `[HEALTH]`

## 3. 取回日志

通过 MTP 的“系统”盘复制：

- `bambulab.log`
- `bambulab.log.1` / `.2` / `.3`（存在就取）
- `bambu_health.txt`
- `bambulab_status.txt`
- `bambu_supervisor.log`（app 启动/退出码/重启记录）

按时间从旧到新拼起来：

```sh
cat bambulab.log.3 bambulab.log.2 bambulab.log.1 bambulab.log > all.log
```

## 4. 摘要

```sh
python3 tools/health_summary.py all.log
```

输出示例：

```text
samples          : 1440
app starts       : 1  (1 expected)
duration         : 86400 s (~24.00 h)
RSS KB           : min 7000 / max 7600 / last 7300 / delta 300
WiFi             : 192.168.6.147
RSSI dBm         : min -60 / max -27 / last -40
link samples     : {'LAN': 1438, 'LAN失败→云端': 2}
camera states    : {'实时画面': 1430, '摄像头流中断，重连中': 10}
frames           : +170000
decode errors    : +0
connect errors   : +1
connects         : +2
reconnects       : +1
max frame age    : 7 s
gaps >120s       : none
```

## 5. 判定

优先看：

- `app starts` 应为 1；大于 1 说明重启过；
- `RSS delta` 不应持续单调上涨（首 5 分钟预热可忽略）；
- `frames` 应持续增长；
- `decode errors`/`connect errors` 不应快速增长；
- `gaps >120s` 不应出现；出现说明进程或系统卡住；
- `camera states` 长期停在“连接失败/正在连接”说明网络或打印机离线。

## 6. 出问题时

保留：

- 全部 `bambulab.log*`；
- `bambu_health.txt`；
- 问题发生时间、屏幕状态、是否重启/断电；
- 串口最后 100 行（如果能接）。

时间戳在板子未同步 NTP 时可能是 1970，但 `up`/`uptime_s` 是单调的，摘要不依赖绝对时间。
启动首条 `[HEALTH]` 可能在 WiFi 关联前出现，RSSI 记为 -127；摘要已忽略 -127 的 RSSI 统计。
