#include "wifi.h"
#include "log.h"

#include <arpa/inet.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

static int run(const char *cmd)
{
    int rc = system(cmd);
    return rc == 0 ? 0 : -1;
}

int bambu_wifi_has_ip(void)
{
    return run("ip addr show wlan0 2>/dev/null | grep -q 'inet '") == 0;
}

static int contains_unsafe(const char *s)
{
    for (; s && *s; s++) {
        if (*s == '"' || *s == '\\' || *s == '\n' || *s == '\r')
            return 1;
    }
    return 0;
}

int bambu_wifi_ip(char *out, size_t len)
{
    if (!out || !len) return -1;
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (fd < 0) return -1;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "wlan0");
    int rc = ioctl(fd, SIOCGIFADDR, &ifr);
    close(fd);
    if (rc != 0) return -1;
    struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
    snprintf(out, len, "%s", inet_ntoa(sin->sin_addr));
    return 0;
}

int bambu_wifi_rssi(void)
{
    static int cached = -127;
    static time_t cached_at;
    time_t now = time(NULL);
    if (cached_at && now - cached_at < 5) return cached;

    int rssi = -127;
    FILE *f = fopen("/proc/net/wireless", "r");
    if (f) {
        char line[256];
        while (fgets(line, sizeof(line), f)) {
            if (strncmp(line, "wlan0:", 6) != 0) continue;
            char status[32];
            int link = 0;
            float level = 0;
            char *p = strchr(line, ':');
            if (p && sscanf(p + 1, "%31s %d %f", status, &link, &level) == 3)
                rssi = (int)level;
            break;
        }
        fclose(f);
    } else {
        FILE *p = popen("iw dev wlan0 station dump 2>/dev/null", "r");
        if (p) {
            char line[256];
            while (fgets(line, sizeof(line), p)) {
                char *s = strstr(line, "signal:");
                if (s) { rssi = atoi(s + 7); break; }
            }
            pclose(p);
        }
    }
    cached = rssi;
    cached_at = now;
    return rssi;
}

int bambu_wifi_apply(const bambu_config_t *cfg)
{
    if (!cfg) return -1;

    if (!cfg->wifi_ssid[0]) {
        if (bambu_wifi_has_ip()) {
            BAMBU_LOGI("未填写 Wi-Fi，沿用系统现有连接（wlan0 已获取 IP）");
            return 0;
        }
        BAMBU_LOGW("未填写 Wi-Fi，且 wlan0 当前没有 IPv4 地址");
        return -1;
    }

    if (contains_unsafe(cfg->wifi_ssid) || contains_unsafe(cfg->wifi_password)) {
        BAMBU_LOGE("Wi-Fi SSID/密码包含不支持的字符（引号、反斜杠或换行）");
        return -1;
    }

    const char *path = "/tmp/bambu-wpa.conf";
    FILE *fp = fopen(path, "w");
    if (!fp) {
        BAMBU_LOGE("无法写入临时 Wi-Fi 配置 %s", path);
        return -1;
    }
    fprintf(fp, "ctrl_interface=/var/run/wpa_supplicant\n");
    fprintf(fp, "update_config=1\n\n");
    fprintf(fp, "network={\n");
    fprintf(fp, "\tssid=\"%s\"\n", cfg->wifi_ssid);
    fprintf(fp, "\tpsk=\"%s\"\n", cfg->wifi_password);
    fprintf(fp, "}\n");
    fclose(fp);

    BAMBU_LOGI("正在配置 Wi-Fi：SSID=%s", cfg->wifi_ssid);
    run("killall wpa_supplicant 2>/dev/null");
    usleep(300 * 1000);
    if (run("wpa_supplicant -B -i wlan0 -c /tmp/bambu-wpa.conf 2>/dev/null") != 0) {
        BAMBU_LOGE("wpa_supplicant 启动失败，请检查 wlan0 和密码");
        return -1;
    }

    for (int i = 0; i < 15; i++) {
        if (bambu_wifi_has_ip()) {
            BAMBU_LOGI("Wi-Fi 已连接并获取到 IP");
            return 0;
        }
        usleep(1000 * 1000);
    }

    BAMBU_LOGW("Wi-Fi 连接后 15 秒内未获取到 IP，尝试 dhcp");
    run("udhcpc -i wlan0 -b -t 8 -T 3 >/dev/null 2>&1");
    if (bambu_wifi_has_ip()) {
        BAMBU_LOGI("dhcp 成功，Wi-Fi 可用");
        return 0;
    }

    BAMBU_LOGE("Wi-Fi 未获取到 IP，请检查 SSID/密码或路由器");
    return -1;
}
