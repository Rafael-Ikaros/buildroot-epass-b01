#include "camera.h"
#include "log.h"
#include "camera_rtsp.h"
#include "cedrus_dec.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <openssl/err.h>
#include <jpeglib.h>
#include <openssl/ssl.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>


#define CAM_PORT 6000
#define CAM_PREVIEW_W 800
#define CAM_PREVIEW_H 600
#define CAM_MAX_FRAME (1024 * 1024)

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1000000.0;
}

static pthread_t g_thread;
static pthread_t g_rtsp_thread;
static int g_rtsp_thread_started;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile int g_stop;
static volatile int g_started;
static int g_sock = -1;
static char g_ip[48];
static char g_access_code[64];
static char g_model[32];

static uint16_t *g_buf[3];
static volatile int g_pub;
static volatile int g_prev;
static volatile int g_ready;
static volatile uint32_t g_seq;
static char g_state[96] = "摄像头未启动";
static unsigned long g_frames;
static unsigned long g_decode_errors;
static unsigned long g_connect_errors;
static unsigned long g_connects;
static unsigned long g_reconnects;
static time_t g_last_frame_at;
static time_t g_last_err_log_at;
static unsigned long g_frame_log_div;

static void set_state(const char *msg)
{
    pthread_mutex_lock(&g_lock);
    if (msg) snprintf(g_state, sizeof(g_state), "%s", msg);
    pthread_mutex_unlock(&g_lock);
}

const char *bambu_camera_state_text(void)
{
    return g_state;
}

void bambu_camera_get_stats(bambu_camera_stats_t *out)
{
    if (!out) return;
    pthread_mutex_lock(&g_lock);
    out->frames = g_frames;
    out->decode_errors = g_decode_errors;
    out->connect_errors = g_connect_errors;
    out->connects = g_connects;
    out->reconnects = g_reconnects;
    out->last_frame_age_s = g_last_frame_at ? (long)(time(NULL) - g_last_frame_at) : -1;
    pthread_mutex_unlock(&g_lock);
}

static void count_connect_error(void)
{
    pthread_mutex_lock(&g_lock);
    g_connect_errors++;
    pthread_mutex_unlock(&g_lock);
}

static void log_connect_error(const char *msg)
{
    time_t now = time(NULL);
    if (now - g_last_err_log_at >= 30) {
        g_last_err_log_at = now;
        BAMBU_LOGW("%s", msg);
    }
}

static void count_decode_error(void)
{
    pthread_mutex_lock(&g_lock);
    g_decode_errors++;
    pthread_mutex_unlock(&g_lock);
}

static int tcp_connect(const char *ip, int timeout_sec)
{
    struct addrinfo hints = { 0 };
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    struct addrinfo *res = NULL;
    char port[8];
    snprintf(port, sizeof(port), "%d", CAM_PORT);

    if (getaddrinfo(ip, port, &hints, &res) != 0)
        return -1;

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        return -1;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    if (rc != 0 && errno != EINPROGRESS) {
        close(fd);
        freeaddrinfo(res);
        return -1;
    }

    fd_set wfds;
    FD_ZERO(&wfds);
    FD_SET(fd, &wfds);
    struct timeval tv = { .tv_sec = timeout_sec, .tv_usec = 0 };
    rc = select(fd + 1, NULL, &wfds, NULL, &tv);
    if (rc <= 0) {
        close(fd);
        freeaddrinfo(res);
        return -1;
    }

    int err = 0;
    socklen_t len = sizeof(err);
    getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len);
    if (err != 0) {
        close(fd);
        freeaddrinfo(res);
        return -1;
    }

    fcntl(fd, F_SETFL, flags);
    struct timeval io = { .tv_sec = 5, .tv_usec = 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &io, sizeof(io));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &io, sizeof(io));
    freeaddrinfo(res);
    return fd;
}

static int ssl_read_all(SSL *ssl, uint8_t *buf, size_t need)
{
    size_t got = 0;
    double deadline = now_ms() + 8000.0;
    while (got < need && !g_stop) {
        if (now_ms() > deadline) return -1;
        int n = SSL_read(ssl, buf + got, (int)(need - got));
        if (n > 0) {
            got += (size_t)n;
            continue;
        }
        int e = SSL_get_error(ssl, n);
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE) {
            int fd = SSL_get_fd(ssl);
            if (fd < 0) return -1;
            fd_set fds;
            FD_ZERO(&fds);
            FD_SET(fd, &fds);
            struct timeval tv = { .tv_sec = 0, .tv_usec = 200000 };
            int rc = select(fd + 1,
                            e == SSL_ERROR_WANT_READ ? &fds : NULL,
                            e == SSL_ERROR_WANT_WRITE ? &fds : NULL,
                            NULL, &tv);
            if (rc < 0) return -1;
            continue;
        }
        return -1;
    }
    return got == need ? 0 : -1;
}

static int ssl_write_all(SSL *ssl, const uint8_t *buf, size_t need)
{
    size_t put = 0;
    double deadline = now_ms() + 8000.0;
    while (put < need) {
        if (now_ms() > deadline) return -1;
        int n = SSL_write(ssl, buf + put, (int)(need - put));
        if (n > 0) {
            put += (size_t)n;
            continue;
        }
        int e = SSL_get_error(ssl, n);
        if (e == SSL_ERROR_WANT_READ || e == SSL_ERROR_WANT_WRITE)
            continue;
        return -1;
    }
    return 0;
}

struct cam_jpeg_error {
    struct jpeg_error_mgr pub;
    jmp_buf jump;
};

static void cam_jpeg_error_exit(j_common_ptr cinfo)
{
    struct cam_jpeg_error *err = (struct cam_jpeg_error *)cinfo->err;
    longjmp(err->jump, 1);
}

static void decode_jpeg(const uint8_t *jpeg, size_t len)
{
    double t_start = now_ms();

    struct jpeg_decompress_struct cinfo;
    struct cam_jpeg_error jerr;
    cinfo.err = jpeg_std_error(&jerr.pub);
    jerr.pub.error_exit = cam_jpeg_error_exit;
    if (setjmp(jerr.jump)) {
        jpeg_destroy_decompress(&cinfo);
        BAMBU_LOGW("摄像头 JPEG 解码失败（%zu 字节）", len);
        return;
    }

    jpeg_create_decompress(&cinfo);
    jpeg_mem_src(&cinfo, (unsigned char *)jpeg, (unsigned long)len);
    jpeg_read_header(&cinfo, TRUE);

    /* A1 原生 1536x1080：直接 1/4 DCT 缩放，避免全尺寸解码 */
    cinfo.scale_num = 1;
    if (cinfo.image_width >= 1280)
        cinfo.scale_denom = 2;
    else
        cinfo.scale_denom = 1;

    jpeg_start_decompress(&cinfo);
    double t_setup = now_ms();
    int iw = (int)cinfo.output_width;
    int ih = (int)cinfo.output_height;
    size_t stride = (size_t)iw * 3;
    unsigned char *rgb = malloc(stride * ih);
    if (!rgb) {
        jpeg_destroy_decompress(&cinfo);
        BAMBU_LOGE("摄像头解码缓冲分配失败");
        return;
    }

    while (cinfo.output_scanline < cinfo.output_height) {
        JSAMPROW row = rgb + (size_t)cinfo.output_scanline * stride;
        jpeg_read_scanlines(&cinfo, &row, 1);
    }
    double t_scan = now_ms();
    jpeg_finish_decompress(&cinfo);
    int orig_w = (int)cinfo.image_width;
    int orig_h = (int)cinfo.image_height;
    jpeg_destroy_decompress(&cinfo);

    int ow = iw, oh = ih;
    if (iw > CAM_PREVIEW_W || ih > CAM_PREVIEW_H) {
        float scale = (float)CAM_PREVIEW_W / (float)iw;
        float sy = (float)CAM_PREVIEW_H / (float)ih;
        if (sy < scale) scale = sy;
        ow = (int)(iw * scale);
        oh = (int)(ih * scale);
        if (ow < 1) ow = 1;
        if (oh < 1) oh = 1;
    }
    int ox = (CAM_PREVIEW_W - ow) / 2;
    int oy = (CAM_PREVIEW_H - oh) / 2;

    int idx = 0;
    while (idx == g_pub || idx == g_prev) idx++;
    uint16_t *dst = g_buf[idx];
    memset(dst, 0, (size_t)CAM_PREVIEW_W * CAM_PREVIEW_H * 2);

    for (int y = 0; y < oh; y++) {
        int src_y = (ow == iw && oh == ih) ? y : y * ih / oh;
        const unsigned char *row = rgb + (size_t)src_y * stride;
        uint16_t *out = dst + (size_t)(oy + y) * CAM_PREVIEW_W + ox;
        for (int x = 0; x < ow; x++) {
            int src_x = (ow == iw && oh == ih) ? x : x * iw / ow;
            const unsigned char *p = row + (size_t)src_x * 3;
            out[x] = (uint16_t)(((p[0] >> 3) << 11) |
                                ((p[1] >> 2) << 5) |
                                (p[2] >> 3));
        }
    }
    free(rgb);

    double t_end = now_ms();
    BAMBU_LOGD("摄像头画面：JPEG %dx%d（%zu 字节，setup %.0f / scan %.0f / resize %.0f / total %.0f ms）→ 预览 %dx%d",
               orig_w, orig_h, len, t_setup - t_start, t_scan - t_setup,
               t_end - t_scan, t_end - t_start, ow, oh);

    pthread_mutex_lock(&g_lock);
    g_prev = g_pub;
    g_pub = idx;
    g_seq++;
    g_ready = 1;
    g_frames++;
    g_last_frame_at = time(NULL);
    g_frame_log_div++;
    unsigned long frames = g_frames;
    pthread_mutex_unlock(&g_lock);

    if (frames == 1) set_state("实时画面");

    /* 默认 info 下每 30 帧留一条，避免逐帧刷日志把连续测试日志冲掉 */
    if ((g_frame_log_div % 30) == 1)
        BAMBU_LOGI("摄像头：累计 %lu 帧，最近 %.0f ms/帧", frames, t_end - t_start);
}

static void *camera_thread(void *arg)
{
    (void)arg;
    SSL_CTX *ctx = SSL_CTX_new(TLS_client_method());
    if (!ctx) {
        BAMBU_LOGE("创建摄像头 TLS 上下文失败");
        return NULL;
    }
    SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);

    uint8_t *frame = malloc(CAM_MAX_FRAME);
    uint8_t auth[80];
    memset(auth, 0, sizeof(auth));
    uint32_t payload = 0x40;
    uint32_t type = 0x3000;
    memcpy(auth, &payload, 4);
    memcpy(auth + 4, &type, 4);
    strncpy((char *)auth + 16, "bblp", 31);
    strncpy((char *)auth + 48, g_access_code, 31);

    while (!g_stop && frame) {
        set_state("正在连接摄像头…");
        int fd = tcp_connect(g_ip, 5);
        if (fd < 0) {
            count_connect_error();
            log_connect_error("摄像头 TCP 连接失败");
            set_state("摄像头连接失败");
            sleep(5);
            continue;
        }

        pthread_mutex_lock(&g_lock);
        g_sock = fd;
        pthread_mutex_unlock(&g_lock);

        SSL *ssl = SSL_new(ctx);
        if (!ssl || SSL_set_fd(ssl, fd) != 1 || SSL_connect(ssl) != 1) {
            count_connect_error();
            log_connect_error("摄像头 TLS 握手失败");
            set_state("摄像头 TLS 失败");
            if (ssl) SSL_free(ssl);
            close(fd);
            pthread_mutex_lock(&g_lock);
            g_sock = -1;
            pthread_mutex_unlock(&g_lock);
            sleep(5);
            continue;
        }

        if (ssl_write_all(ssl, auth, sizeof(auth)) != 0) {
            BAMBU_LOGW("摄像头认证包发送失败");
            SSL_free(ssl);
            close(fd);
            pthread_mutex_lock(&g_lock);
            g_sock = -1;
            pthread_mutex_unlock(&g_lock);
            sleep(5);
            continue;
        }

        pthread_mutex_lock(&g_lock);
        g_connects++;
        pthread_mutex_unlock(&g_lock);
        set_state("已连接，等待首帧…");
        BAMBU_LOGI("摄像头已连接 %s:%d，等待 JPEG 帧", g_ip, CAM_PORT);

        uint8_t hdr[16];
        while (!g_stop) {
            if (ssl_read_all(ssl, hdr, sizeof(hdr)) != 0)
                break;
            uint32_t len = 0;
            memcpy(&len, hdr, 4);
            if (len < 4 || len > CAM_MAX_FRAME) {
                BAMBU_LOGW("摄像头帧长度异常：%u", len);
                break;
            }
            if (ssl_read_all(ssl, frame, len) != 0)
                break;
            if (frame[0] == 0xff && frame[1] == 0xd8)
                decode_jpeg(frame, len);
        }

        SSL_free(ssl);
        close(fd);
        pthread_mutex_lock(&g_lock);
        g_sock = -1;
        pthread_mutex_unlock(&g_lock);
        if (!g_stop) {
            pthread_mutex_lock(&g_lock);
            g_reconnects++;
            pthread_mutex_unlock(&g_lock);
            set_state("摄像头流中断，重连中");
            log_connect_error("摄像头流中断，5 秒后重连");
            sleep(5);
        }
    }

    free(frame);
    SSL_CTX_free(ctx);
    return NULL;
}

static int is_jpeg_camera_model(const char *model)
{
    /* 当前只适配 A1 / A1 mini 的本地 JPEG 摄像头；X1/P1/H3C 不投入 */
    return !strcasecmp(model, "A1") || !strcasecmp(model, "A1MINI");
}

static void *rtsp_probe_thread(void *arg)
{
    char *url = arg;
    char err[160] = "";
    set_state("X2D RTSPS 探测中…");
    if (bambu_rtsp_probe(url, err, sizeof(err)) == 0) {
        char derr[128] = "";
        if (cedrus_decoder_probe(derr, sizeof(derr)) == 0)
            BAMBU_LOGI("X2D RTSPS 已连通；Cedrus H.264 解码节点就绪");
        else
            BAMBU_LOGW("X2D RTSPS 已连通；Cedrus 解码不可用：%s", derr);
        set_state("X2D RTSPS 已连通（待 H.264 解码）");
        BAMBU_LOGI("X2D RTSPS 探测成功；H.264 解码尚未接入");
    } else {
        set_state("X2D RTSPS 不可用");
        BAMBU_LOGW("X2D RTSPS 探测失败：%s", err);
    }
    free(url);
    return NULL;
}

int bambu_camera_start(const bambu_config_t *cfg)
{
    if (!cfg || !cfg->camera) return -1;
    if (!strcasecmp(cfg->printer_model, "X2D")) {
        if (!strcasecmp(cfg->camera_protocol, "none")) {
            set_state("X2D 未启用本地相机");
            return -1;
        }
        char url[192];
        if (cfg->rtsp_url[0]) {
            snprintf(url, sizeof(url), "%s", cfg->rtsp_url);
        } else if (cfg->printer_ip[0] && cfg->access_code[0]) {
            snprintf(url, sizeof(url),
                     "rtsps://bblp:%s@%s:322/streaming/live/1",
                     cfg->access_code, cfg->printer_ip);
        } else {
            set_state("X2D 缺 printer_ip/access_code");
            BAMBU_LOGW("X2D 本地流需要 printer_ip 和 access_code（或显式 rtsp_url）");
            return -1;
        }
        char *copy = strdup(url);
        if (!copy) return -1;
        if (pthread_create(&g_rtsp_thread, NULL, rtsp_probe_thread, copy) != 0) {
            free(copy);
            BAMBU_LOGE("创建 X2D RTSPS 探测线程失败");
            return -1;
        }
        g_rtsp_thread_started = 1;
        BAMBU_LOGI("X2D RTSPS 探测线程已启动（不消费视频）");
        return 0;
    }
    if (!is_jpeg_camera_model(cfg->printer_model)) {
        BAMBU_LOGW("机型 %s 的摄像头不是 A1/A1mini JPEG，当前版本未接", cfg->printer_model);
        set_state("该机型摄像头暂不支持");
        return -1;
    }

    snprintf(g_ip, sizeof(g_ip), "%s", cfg->printer_ip);
    snprintf(g_access_code, sizeof(g_access_code), "%s", cfg->access_code);
    snprintf(g_model, sizeof(g_model), "%s", cfg->printer_model);
    g_stop = 0;
    g_ready = 0;
    g_pub = 0;
    g_prev = 1;
    for (int i = 0; i < 3; i++)
        g_buf[i] = calloc((size_t)CAM_PREVIEW_W * CAM_PREVIEW_H, 2);
    if (!g_buf[0] || !g_buf[1] || !g_buf[2]) {
        for (int i = 0; i < 3; i++) free(g_buf[i]);
        for (int i = 0; i < 3; i++) g_buf[i] = NULL;
        BAMBU_LOGE("摄像头预览缓冲分配失败");
        return -1;
    }

    if (pthread_create(&g_thread, NULL, camera_thread, NULL) != 0) {
        for (int i = 0; i < 3; i++) free(g_buf[i]);
        for (int i = 0; i < 3; i++) g_buf[i] = NULL;
        BAMBU_LOGE("创建摄像头线程失败");
        return -1;
    }
    g_started = 1;
    BAMBU_LOGI("摄像头线程已启动（P1/A1 JPEG over TLS:%d）", CAM_PORT);
    return 0;
}

void bambu_camera_stop(void)
{
    if (g_rtsp_thread_started) {
        pthread_join(g_rtsp_thread, NULL);
        g_rtsp_thread_started = 0;
    }
    if (!g_started) return;
    g_stop = 1;
    pthread_mutex_lock(&g_lock);
    if (g_sock >= 0)
        shutdown(g_sock, SHUT_RDWR);
    pthread_mutex_unlock(&g_lock);
    pthread_join(g_thread, NULL);
    for (int i = 0; i < 3; i++) free(g_buf[i]);
    for (int i = 0; i < 3; i++) g_buf[i] = NULL;
    g_started = 0;
}

int bambu_camera_get_preview(uint16_t **pixels, int *width, int *height,
                             uint32_t *seq)
{
    pthread_mutex_lock(&g_lock);
    if (!g_ready || !g_buf[g_pub]) {
        pthread_mutex_unlock(&g_lock);
        return -1;
    }
    if (pixels) *pixels = g_buf[g_pub];
    if (width) *width = CAM_PREVIEW_W;
    if (height) *height = CAM_PREVIEW_H;
    if (seq) *seq = g_seq;
    pthread_mutex_unlock(&g_lock);
    return 0;
}
