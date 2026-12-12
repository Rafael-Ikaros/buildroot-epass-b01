#pragma once

#include <stddef.h>

/* 只探测 Cedrus V4L2 M2M 能力；成功返回 0 并写可用格式到日志。 */
int cedrus_decoder_probe(char *err, size_t errlen);
