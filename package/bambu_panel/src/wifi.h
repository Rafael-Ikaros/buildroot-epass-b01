#pragma once

#include "config.h"

/* 按配置应用 Wi-Fi：配置了 SSID 就写临时 wpa_supplicant 配置并重启它；
 * 未配置则沿用系统现有连接。返回 0 表示 wlan0 最终有 IPv4 地址。 */
int bambu_wifi_apply(const bambu_config_t *cfg);
int bambu_wifi_has_ip(void);

/* wlan0 IPv4；成功返回 0 */
int bambu_wifi_ip(char *out, size_t len);

/* wlan0 信号 dBm；不可用时返回 -127 */
int bambu_wifi_rssi(void);
