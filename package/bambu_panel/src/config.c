#include "config.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static char *trim(char *s)
{
    if (!s) return s;
    while (*s && isspace((unsigned char)*s)) s++;
    char *end = s + strlen(s);
    while (end > s && isspace((unsigned char)end[-1])) *--end = 0;
    return s;
}

static void copy_str(char *dst, size_t cap, const char *src)
{
    if (!dst || cap == 0) return;
    if (!src) src = "";
    snprintf(dst, cap, "%s", src);
}

static void unquote(char *s)
{
    size_t n = strlen(s);
    if (n >= 2 && ((s[0] == '"' && s[n - 1] == '"') ||
                   (s[0] == '\'' && s[n - 1] == '\''))) {
        memmove(s, s + 1, n - 2);
        s[n - 2] = 0;
    }
}

void bambu_config_defaults(bambu_config_t *cfg)
{
    if (!cfg) return;
    memset(cfg, 0, sizeof(*cfg));
    cfg->mode = BAMBU_MODE_LAN;
    cfg->tls_verify = 0;
    cfg->camera = 1;
    snprintf(cfg->camera_protocol, sizeof(cfg->camera_protocol), "auto");
    cfg->keys_enable = 0;
    cfg->rotation = 0;
    snprintf(cfg->window_corner, sizeof(cfg->window_corner), "tr");
    copy_str(cfg->language, sizeof(cfg->language), "zh");
    copy_str(cfg->log_level, sizeof(cfg->log_level), "info");
}

const char *bambu_mode_name(bambu_mode_t mode)
{
    switch (mode) {
    case BAMBU_MODE_MOCK: return "mock";
    case BAMBU_MODE_CLOUD: return "cloud";
    case BAMBU_MODE_LAN:
    default: return "lan";
    }
}

static int parse_mode(const char *v, bambu_mode_t *out)
{
    if (!strcasecmp(v, "lan")) { *out = BAMBU_MODE_LAN; return 0; }
    if (!strcasecmp(v, "mock")) { *out = BAMBU_MODE_MOCK; return 0; }
    if (!strcasecmp(v, "cloud")) { *out = BAMBU_MODE_CLOUD; return 0; }
    return -1;
}

int bambu_config_load(const char *path, bambu_config_t *cfg,
                      char *err, size_t errlen)
{
    if (!path || !cfg) return -1;
    bambu_config_defaults(cfg);

    FILE *fp = fopen(path, "r");
    if (!fp) {
        if (err && errlen)
            snprintf(err, errlen, "无法打开配置文件 %s", path);
        return -1;
    }

    char line[8192];
    int lineno = 0;
    while (fgets(line, sizeof(line), fp)) {
        lineno++;
        char *p = trim(line);
        if (!*p || *p == '#' || *p == ';') continue;

        char *eq = strchr(p, '=');
        if (!eq) {
            if (err && errlen)
                snprintf(err, errlen, "第 %d 行缺少等号：%s", lineno, p);
            fclose(fp);
            return -1;
        }
        *eq = 0;
        char *key = trim(p);
        char *val = trim(eq + 1);
        unquote(val);

        if (!strcasecmp(key, "mode")) {
            if (parse_mode(val, &cfg->mode) != 0) {
                if (err && errlen)
                    snprintf(err, errlen, "未知 mode：%s（应为 lan/mock/cloud）", val);
                fclose(fp);
                return -1;
            }
        } else if (!strcasecmp(key, "wifi_ssid")) {
            copy_str(cfg->wifi_ssid, sizeof(cfg->wifi_ssid), val);
        } else if (!strcasecmp(key, "wifi_password")) {
            copy_str(cfg->wifi_password, sizeof(cfg->wifi_password), val);
        } else if (!strcasecmp(key, "printer_ip")) {
            copy_str(cfg->printer_ip, sizeof(cfg->printer_ip), val);
        } else if (!strcasecmp(key, "printer_serial")) {
            copy_str(cfg->printer_serial, sizeof(cfg->printer_serial), val);
        } else if (!strcasecmp(key, "access_code")) {
            copy_str(cfg->access_code, sizeof(cfg->access_code), val);
        } else if (!strcasecmp(key, "printer_name")) {
            copy_str(cfg->printer_name, sizeof(cfg->printer_name), val);
        } else if (!strcasecmp(key, "printer_model")) {
            copy_str(cfg->printer_model, sizeof(cfg->printer_model), val);
        } else if (!strcasecmp(key, "tls_verify")) {
            cfg->tls_verify = atoi(val) ? 1 : 0;
        } else if (!strcasecmp(key, "camera")) {
            cfg->camera = atoi(val) ? 1 : 0;
        } else if (!strcasecmp(key, "camera_protocol")) {
            if (strcasecmp(val, "auto") && strcasecmp(val, "jpeg") &&
                strcasecmp(val, "rtsp") && strcasecmp(val, "none")) {
                if (err && errlen)
                    snprintf(err, errlen, "camera_protocol 只能是 auto/jpeg/rtsp/none");
                fclose(fp);
                return -1;
            }
            copy_str(cfg->camera_protocol, sizeof(cfg->camera_protocol), val);
        } else if (!strcasecmp(key, "rtsp_url")) {
            copy_str(cfg->rtsp_url, sizeof(cfg->rtsp_url), val);
        } else if (!strcasecmp(key, "keys_enable") || !strcasecmp(key, "keys")) {
            cfg->keys_enable = atoi(val) ? 1 : 0;
        } else if (!strcasecmp(key, "window_corner") || !strcasecmp(key, "window_pos")) {
            if (strcasecmp(val, "tr") && strcasecmp(val, "tl") &&
                strcasecmp(val, "br") && strcasecmp(val, "bl")) {
                if (err && errlen)
                    snprintf(err, errlen, "window_corner 只能是 tr/tl/br/bl");
                fclose(fp);
                return -1;
            }
            snprintf(cfg->window_corner, sizeof(cfg->window_corner), "%s", val);
        } else if (!strcasecmp(key, "rotation") || !strcasecmp(key, "angle")) {
            int r = atoi(val);
            if (r != 0 && r != 90 && r != 180 && r != 270) {
                if (err && errlen)
                    snprintf(err, errlen, "rotation 只能是 0/90/180/270（当前 %s）", val);
                fclose(fp);
                return -1;
            }
            cfg->rotation = r;
        } else if (!strcasecmp(key, "cloud_account")) {
            copy_str(cfg->cloud_account, sizeof(cfg->cloud_account), val);
        } else if (!strcasecmp(key, "cloud_token")) {
            copy_str(cfg->cloud_token, sizeof(cfg->cloud_token), val);
        } else if (!strcasecmp(key, "cloud_serial")) {
            copy_str(cfg->cloud_serial, sizeof(cfg->cloud_serial), val);
        } else if (!strcasecmp(key, "language")) {
            copy_str(cfg->language, sizeof(cfg->language), val);
        } else if (!strcasecmp(key, "log_level")) {
            copy_str(cfg->log_level, sizeof(cfg->log_level), val);
        } else {
            /* 未知键不致命，保留给上位机/未来字段使用 */
        }
    }
    fclose(fp);
    return 0;
}

int bambu_config_validate(const bambu_config_t *cfg,
                          char *err, size_t errlen)
{
    if (!cfg) {
        if (err && errlen) snprintf(err, errlen, "配置为空");
        return -1;
    }

    if (cfg->wifi_ssid[0] && !cfg->wifi_password[0]) {
        if (err && errlen) snprintf(err, errlen, "wifi_ssid 已填写，但 wifi_password 为空");
        return -1;
    }

    if (cfg->mode == BAMBU_MODE_MOCK)
        return 0;

    if (cfg->mode == BAMBU_MODE_CLOUD) {
        if (!cfg->cloud_token[0] || !cfg->cloud_account[0]) {
            if (err && errlen)
                snprintf(err, errlen, "云端模式需要 cloud_account 和 cloud_token；请先用上位机登录并写入");
            return -1;
        }
        if (!cfg->printer_serial[0] && !cfg->cloud_serial[0]) {
            if (err && errlen)
                snprintf(err, errlen, "云端模式需要打印机序列号（printer_serial/cloud_serial）");
            return -1;
        }
        return 0;
    }

    if (!cfg->printer_ip[0] || !cfg->printer_serial[0] || !cfg->access_code[0]) {
        if (err && errlen)
            snprintf(err, errlen,
                     "LAN 模式需要 printer_ip、printer_serial、access_code");
        return -1;
    }
    if (strlen(cfg->printer_serial) < 8) {
        if (err && errlen) snprintf(err, errlen, "printer_serial 太短（至少 8 位）");
        return -1;
    }
    if (strlen(cfg->access_code) != 8) {
        if (err && errlen)
            snprintf(err, errlen, "access_code 应为 8 位（当前 %zu 位）",
                     strlen(cfg->access_code));
        return -1;
    }
    return 0;
}
