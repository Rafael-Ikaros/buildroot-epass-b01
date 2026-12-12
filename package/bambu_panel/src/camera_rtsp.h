#pragma once

#include <stddef.h>

/*
 * 只做 RTSP/RTSPS 可达性探测：OPTIONS + DESCRIBE，检查 SDP 是否为 H.264。
 * 不启动解码，不消费视频。url 可含 bblp:<access_code> 用户信息。
 * 成功返回 0；失败返回 -1，err 写人类可读原因（不含密码）。
 */
int bambu_rtsp_probe(const char *url, char *err, size_t errlen);
