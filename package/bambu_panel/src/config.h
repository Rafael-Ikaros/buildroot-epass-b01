#pragma once

#include <stddef.h>

typedef enum {
    BAMBU_MODE_LAN = 0,
    BAMBU_MODE_MOCK,
    BAMBU_MODE_CLOUD,
} bambu_mode_t;

typedef struct {
    bambu_mode_t mode;

    /* Wi-Fi：留空则沿用系统现有连接 */
    char wifi_ssid[64];
    char wifi_password[64];

    /* LAN 模式 */
    char printer_ip[48];
    char printer_serial[32];
    char access_code[64];
    char printer_name[64];
    char printer_model[32];
    int tls_verify;
    int camera;              /* 1 = 尝试本地摄像头预览 */
    char camera_protocol[16]; /* auto/jpeg/rtsp/none；X2D 用 rtsp */
    char rtsp_url[192];      /* X2D 本地 RTSPS，留空时按 IP/access_code 推导 */
    int keys_enable;         /* 1 = 启用 5 键控制条 */
    int rotation;            /* 0/90/180/270，重启生效 */
    char window_corner[8];   /* 横屏浮窗：tr/tl/br/bl（观看者视角） */

    /* 云端模式 / LAN 失败回退（上位机登录后写入 account/token/serial） */
    char cloud_account[128];
    char cloud_token[4096];
    char cloud_serial[41];

    /* 通用 */
    char language[8];
    char log_level[16];
} bambu_config_t;

void bambu_config_defaults(bambu_config_t *cfg);

/*
 * 读取 /assets/bambulab.txt。文件不存在或个别字段缺失不会让函数失败，
 * 由 bambu_config_validate() 给出人类可读的错误，便于写进中文日志/状态屏。
 * 返回 0 表示文件成功打开并解析，-1 表示文件打开失败。
 */
int bambu_config_load(const char *path, bambu_config_t *cfg,
                      char *err, size_t errlen);

/* 返回 0 表示配置可用于当前模式，-1 表示 err 中有原因。 */
int bambu_config_validate(const bambu_config_t *cfg,
                          char *err, size_t errlen);

const char *bambu_mode_name(bambu_mode_t mode);
