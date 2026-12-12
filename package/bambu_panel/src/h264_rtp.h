#pragma once

#include <stddef.h>
#include <stdint.h>

typedef void (*h264_nal_cb)(const uint8_t *nal, size_t len, void *user);

typedef struct {
    uint8_t *fu;
    size_t fu_len;
    size_t fu_cap;
    int fu_active;
} h264_depacketizer_t;

void h264_depacketizer_init(h264_depacketizer_t *d);
void h264_depacketizer_free(h264_depacketizer_t *d);

/*
 * 输入一个 RTP 包（含 12 字节头/CSRC/扩展），输出完整 NAL（不含起始码）。
 * 支持单 NAL、STAP-A、FU-A；FU-A 跨包状态保存在 d 中。
 * 返回 0 成功，-1 包格式错误/内存不足。
 */
int h264_depacketizer_push(h264_depacketizer_t *d, const uint8_t *pkt,
                           size_t len, h264_nal_cb cb, void *user);
