#include "h264_rtp.h"

#include <stdlib.h>
#include <string.h>

void h264_depacketizer_init(h264_depacketizer_t *d)
{
    if (d) memset(d, 0, sizeof(*d));
}

void h264_depacketizer_free(h264_depacketizer_t *d)
{
    if (!d) return;
    free(d->fu);
    memset(d, 0, sizeof(*d));
}

static int append(h264_depacketizer_t *d, const uint8_t *data, size_t len)
{
    if (!len) return 0;
    if (d->fu_len + len > d->fu_cap) {
        size_t cap = d->fu_cap ? d->fu_cap : 4096;
        while (cap < d->fu_len + len) cap *= 2;
        uint8_t *p = realloc(d->fu, cap);
        if (!p) return -1;
        d->fu = p;
        d->fu_cap = cap;
    }
    memcpy(d->fu + d->fu_len, data, len);
    d->fu_len += len;
    return 0;
}

int h264_depacketizer_push(h264_depacketizer_t *d, const uint8_t *pkt,
                           size_t len, h264_nal_cb cb, void *user)
{
    if (!d || !pkt || len < 12 || !cb) return -1;
    if ((pkt[0] >> 6) != 2) return -1; /* RTP version 2 */

    size_t off = 12 + 4 * (size_t)(pkt[0] & 0x0f);
    if (len < off) return -1;
    if (pkt[0] & 0x10) { /* header extension */
        if (len < off + 4) return -1;
        size_t ext = ((size_t)pkt[off + 2] << 8) | pkt[off + 3];
        off += 4 + 4 * ext;
        if (len < off) return -1;
    }
    if (off >= len) return 0;

    const uint8_t *p = pkt + off;
    size_t plen = len - off;
    uint8_t nal_type = p[0] & 0x1f;

    if (nal_type >= 1 && nal_type <= 23) {
        cb(p, plen, user);
        return 0;
    }

    if (nal_type == 24) { /* STAP-A */
        size_t i = 1;
        while (i + 2 <= plen) {
            size_t nlen = ((size_t)p[i] << 8) | p[i + 1];
            i += 2;
            if (nlen == 0 || i + nlen > plen) return -1;
            cb(p + i, nlen, user);
            i += nlen;
        }
        return 0;
    }

    if (nal_type == 28) { /* FU-A */
        if (plen < 2) return -1;
        uint8_t fu = p[1];
        int start = (fu >> 7) & 1;
        int end = (fu >> 6) & 1;
        uint8_t orig_type = fu & 0x1f;
        if (start) {
            d->fu_len = 0;
            d->fu_active = 1;
            uint8_t hdr = (uint8_t)((p[0] & 0xe0) | orig_type);
            if (append(d, &hdr, 1) != 0) return -1;
        }
        if (!d->fu_active) return 0;
        if (append(d, p + 2, plen - 2) != 0) return -1;
        if (end) {
            cb(d->fu, d->fu_len, user);
            d->fu_len = 0;
            d->fu_active = 0;
        }
        return 0;
    }

    return 0; /* FU-B/其他类型先忽略 */
}
