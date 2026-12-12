#include "cedrus_dec.h"
#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

int cedrus_decoder_probe(char *err, size_t errlen)
{
    int fd = open("/dev/video0", O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        snprintf(err, errlen, "打开 /dev/video0 失败");
        return -1;
    }

    struct v4l2_capability cap;
    memset(&cap, 0, sizeof(cap));
    if (ioctl(fd, VIDIOC_QUERYCAP, &cap) != 0) {
        close(fd);
        snprintf(err, errlen, "VIDIOC_QUERYCAP 失败");
        return -1;
    }
    if (!(cap.capabilities & (V4L2_CAP_VIDEO_M2M | V4L2_CAP_VIDEO_M2M_MPLANE))) {
        close(fd);
        snprintf(err, errlen, "video0 不是 V4L2 M2M 解码节点");
        return -1;
    }

    struct v4l2_fmtdesc fmt;
    int has_h264 = 0, has_nv12 = 0;
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_OUTPUT_MPLANE;
    while (ioctl(fd, VIDIOC_ENUM_FMT, &fmt) == 0) {
        if (fmt.pixelformat == V4L2_PIX_FMT_H264) has_h264 = 1;
        fmt.index++;
    }
    memset(&fmt, 0, sizeof(fmt));
    fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE_MPLANE;
    while (ioctl(fd, VIDIOC_ENUM_FMT, &fmt) == 0) {
        if (fmt.pixelformat == V4L2_PIX_FMT_NV12) has_nv12 = 1;
        fmt.index++;
    }
    close(fd);

    if (!has_h264 || !has_nv12) {
        snprintf(err, errlen, "Cedrus 缺 H.264 输入或 NV12 输出");
        return -1;
    }
    BAMBU_LOGI("Cedrus 解码节点可用：H.264 → NV12（V4L2 M2M）");
    return 0;
}
