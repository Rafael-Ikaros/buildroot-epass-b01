#define _GNU_SOURCE
#include "camera_rtsp.h"
#include "log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <openssl/evp.h>
#include <openssl/ssl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <unistd.h>

#define RTSP_TIMEOUT 6

static int tcp_connect(const char *host, int port, char *err, size_t errlen)
{
    struct addrinfo hints = { 0 };
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char service[8];
    snprintf(service, sizeof(service), "%d", port);

    struct addrinfo *res = NULL;
    if (getaddrinfo(host, service, &hints, &res) != 0) {
        snprintf(err, errlen, "无法解析 RTSP 主机");
        return -1;
    }

    int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (fd < 0) {
        freeaddrinfo(res);
        snprintf(err, errlen, "创建 RTSP socket 失败");
        return -1;
    }

    int flags = fcntl(fd, F_GETFL, 0);
    fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    int rc = connect(fd, res->ai_addr, res->ai_addrlen);
    if (rc != 0 && errno != EINPROGRESS) {
        close(fd);
        freeaddrinfo(res);
        snprintf(err, errlen, "RTSP TCP 连接失败");
        return -1;
    }
    if (rc != 0) {
        fd_set wfds;
        FD_ZERO(&wfds);
        FD_SET(fd, &wfds);
        struct timeval tv = { RTSP_TIMEOUT, 0 };
        if (select(fd + 1, NULL, &wfds, NULL, &tv) <= 0) {
            close(fd);
            freeaddrinfo(res);
            snprintf(err, errlen, "RTSP TCP 连接超时");
            return -1;
        }
        int soerr = 0;
        socklen_t slen = sizeof(soerr);
        getsockopt(fd, SOL_SOCKET, SO_ERROR, &soerr, &slen);
        if (soerr != 0) {
            close(fd);
            freeaddrinfo(res);
            snprintf(err, errlen, "RTSP TCP 连接失败");
            return -1;
        }
    }
    freeaddrinfo(res);

    fcntl(fd, F_SETFL, flags);
    struct timeval tv = { RTSP_TIMEOUT, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
    return fd;
}

static int write_all(SSL *ssl, int fd, const char *buf, int len)
{
    int off = 0;
    while (off < len) {
        int n = ssl ? SSL_write(ssl, buf + off, len - off) : (int)write(fd, buf + off, len - off);
        if (n <= 0) return -1;
        off += n;
    }
    return 0;
}

static int read_all(SSL *ssl, int fd, char *buf, int len)
{
    int off = 0;
    while (off < len) {
        int n = ssl ? SSL_read(ssl, buf + off, len - off) : (int)read(fd, buf + off, len - off);
        if (n <= 0) return -1;
        off += n;
    }
    return 0;
}

static int read_headers(SSL *ssl, int fd, char *buf, int cap, int *body_at)
{
    int used = 0;
    while (used < cap - 1) {
        int n = ssl ? SSL_read(ssl, buf + used, cap - 1 - used)
                    : (int)read(fd, buf + used, cap - 1 - used);
        if (n <= 0) return -1;
        used += n;
        buf[used] = 0;
        char *end = strstr(buf, "\r\n\r\n");
        if (end) {
            *body_at = (int)(end - buf) + 4;
            return 0;
        }
    }
    return -1;
}

static int parse_status(const char *buf, int *code)
{
    return sscanf(buf, "RTSP/%*d.%*d %d", code) == 1 ? 0 : -1;
}

static int content_length(const char *headers)
{
    const char *p = headers;
    while ((p = strcasestr(p, "\r\nContent-Length:")) != NULL) {
        p += 17;
        while (*p == ' ') p++;
        return atoi(p);
    }
    return 0;
}

static void make_auth(const char *url, char *auth, size_t authlen)
{
    auth[0] = 0;
    const char *p = strstr(url, "://");
    if (!p) return;
    p += 3;
    const char *at = strchr(p, '@');
    if (!at) return;
    char userpass[160];
    size_t n = (size_t)(at - p);
    if (n == 0 || n >= sizeof(userpass)) return;
    memcpy(userpass, p, n);
    userpass[n] = 0;
    unsigned char b64[256];
    int out = EVP_EncodeBlock(b64, (const unsigned char *)userpass, (int)n);
    if (out > 0)
        snprintf(auth, authlen, "Authorization: Basic %.*s\r\n", out, (char *)b64);
    memset(userpass, 0, sizeof(userpass));
}

static int parse_url(const char *url, char *host, size_t hostlen, int *port,
                     char *path, size_t pathlen, int *tls)
{
    const char *p = strstr(url, "://");
    if (!p) return -1;
    *tls = strncasecmp(url, "rtsps://", 8) == 0;
    p += 3;

    const char *at = strchr(p, '@');
    if (at) p = at + 1;

    const char *slash = strchr(p, '/');
    size_t hlen = slash ? (size_t)(slash - p) : strlen(p);
    if (slash) snprintf(path, pathlen, "%s", slash);
    else snprintf(path, pathlen, "/streaming/live/1");

    char hostport[160];
    if (hlen >= sizeof(hostport)) return -1;
    memcpy(hostport, p, hlen);
    hostport[hlen] = 0;

    char *colon = strrchr(hostport, ':');
    *port = *tls ? 322 : 554;
    if (colon) {
        *colon = 0;
        *port = atoi(colon + 1);
    }
    snprintf(host, hostlen, "%s", hostport);
    return host[0] ? 0 : -1;
}

static int request(SSL *ssl, int fd, const char *method, const char *path,
                   const char *auth, int cseq, const char *extra,
                   char *resp, int cap, int *code, int *body_at)
{
    char req[1024];
    snprintf(req, sizeof(req),
             "%s %s RTSP/1.0\r\nCSeq: %d\r\nUser-Agent: BambuPanel/0.1\r\n"
             "%s%s\r\n",
             method, path, cseq, auth, extra);
    if (write_all(ssl, fd, req, (int)strlen(req)) != 0) return -1;
    if (read_headers(ssl, fd, resp, cap, body_at) != 0) return -1;
    if (parse_status(resp, code) != 0) return -1;
    return 0;
}

int bambu_rtsp_probe(const char *url, char *err, size_t errlen)
{
    if (!url || !err || !errlen) return -1;
    err[0] = 0;

    char host[160], path[256], auth[320];
    int port = 0, tls = 0;
    if (parse_url(url, host, sizeof(host), &port, path, sizeof(path), &tls) != 0) {
        snprintf(err, errlen, "RTSP URL 解析失败");
        return -1;
    }
    make_auth(url, auth, sizeof(auth));

    int fd = tcp_connect(host, port, err, errlen);
    if (fd < 0) return -1;

    SSL_CTX *ctx = NULL;
    SSL *ssl = NULL;
    if (tls) {
        ctx = SSL_CTX_new(TLS_client_method());
        if (!ctx) {
            close(fd);
            snprintf(err, errlen, "创建 TLS 上下文失败");
            return -1;
        }
        SSL_CTX_set_verify(ctx, SSL_VERIFY_NONE, NULL);
        ssl = SSL_new(ctx);
        if (!ssl || SSL_set_fd(ssl, fd) != 1 || SSL_connect(ssl) != 1) {
            if (ssl) SSL_free(ssl);
            SSL_CTX_free(ctx);
            close(fd);
            snprintf(err, errlen, "RTSPS TLS 握手失败");
            return -1;
        }
    }

    char resp[8192];
    int code = 0, body_at = 0;
    if (request(ssl, fd, "OPTIONS", path, auth, 1, "", resp, sizeof(resp),
                &code, &body_at) != 0 || code != 200) {
        snprintf(err, errlen, "RTSP OPTIONS 失败（%d）", code);
        goto fail;
    }

    if (request(ssl, fd, "DESCRIBE", path, auth, 2,
                "Accept: application/sdp\r\n", resp, sizeof(resp),
                &code, &body_at) != 0 || code != 200) {
        snprintf(err, errlen, "RTSP DESCRIBE 失败（%d）", code);
        goto fail;
    }

    int clen = content_length(resp);
    char *body = malloc((size_t)clen + 1);
    if (!body) {
        snprintf(err, errlen, "SDP 内存不足");
        goto fail;
    }
    int have = (int)strlen(resp) - body_at;
    if (have > clen) have = clen;
    if (have > 0) memcpy(body, resp + body_at, (size_t)have);
    if (clen > have && read_all(ssl, fd, body + have, clen - have) != 0) {
        free(body);
        snprintf(err, errlen, "读取 SDP 失败");
        goto fail;
    }
    body[clen] = 0;

    BAMBU_LOGI("X2D RTSPS 探测：OPTIONS/DESCRIBE 200，SDP %d 字节", clen);
    for (int i = 0; i < clen && i < 2000; i++) {
        if (body[i] == '\r' || body[i] == '\n') body[i] = ' ';
    }
    if (!strcasestr(body, "H264") && !strcasestr(body, "H.264")) {
        free(body);
        snprintf(err, errlen, "SDP 未发现 H.264");
        goto fail;
    }
    free(body);

    if (ssl) SSL_free(ssl);
    if (ctx) SSL_CTX_free(ctx);
    close(fd);
    return 0;

fail:
    if (ssl) SSL_free(ssl);
    if (ctx) SSL_CTX_free(ctx);
    close(fd);
    return -1;
}
