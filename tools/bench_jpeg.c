#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <jpeglib.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

struct err_mgr {
    struct jpeg_error_mgr pub;
    jmp_buf jump;
};

static void err_exit(j_common_ptr cinfo)
{
    struct err_mgr *e = (struct err_mgr *)cinfo->err;
    longjmp(e->jump, 1);
}

static double now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000.0 + ts.tv_nsec / 1000000.0;
}

static unsigned char *read_file(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return NULL; }
    unsigned char *buf = malloc((size_t)n);
    if (!buf || fread(buf, 1, (size_t)n, f) != (size_t)n) {
        free(buf); fclose(f); return NULL;
    }
    fclose(f);
    *len = (size_t)n;
    return buf;
}

static int run_one(const char *path, const unsigned char *jpg, size_t len,
                   int denom, int loops)
{
    double best = 1e9, sum = 0;
    int ow = 0, oh = 0;
    for (int it = 0; it < loops; it++) {
        struct jpeg_decompress_struct cinfo;
        struct err_mgr jerr;
        cinfo.err = jpeg_std_error(&jerr.pub);
        jerr.pub.error_exit = err_exit;
        if (setjmp(jerr.jump)) {
            jpeg_destroy_decompress(&cinfo);
            return -1;
        }
        jpeg_create_decompress(&cinfo);
        jpeg_mem_src(&cinfo, (unsigned char *)jpg, (unsigned long)len);
        jpeg_read_header(&cinfo, TRUE);
        cinfo.scale_num = 1;
        cinfo.scale_denom = denom;
        jpeg_start_decompress(&cinfo);
        ow = (int)cinfo.output_width;
        oh = (int)cinfo.output_height;
        size_t stride = (size_t)ow * 3;
        unsigned char *rgb = malloc(stride * (size_t)oh);
        uint16_t *out = malloc((size_t)ow * (size_t)oh * 2);
        if (!rgb || !out) {
            free(rgb); free(out);
            jpeg_destroy_decompress(&cinfo);
            return -2;
        }
        double t0 = now_ms();
        while (cinfo.output_scanline < cinfo.output_height) {
            JSAMPROW row = rgb + (size_t)cinfo.output_scanline * stride;
            jpeg_read_scanlines(&cinfo, &row, 1);
        }
        double t1 = now_ms();
        for (int y = 0; y < oh; y++) {
            unsigned char *row = rgb + (size_t)y * stride;
            uint16_t *dst = out + (size_t)y * ow;
            for (int x = 0; x < ow; x++) {
                dst[x] = (uint16_t)(((row[x*3] >> 3) << 11) |
                                    ((row[x*3+1] >> 2) << 5) |
                                    (row[x*3+2] >> 3));
            }
        }
        double t2 = now_ms();
        jpeg_finish_decompress(&cinfo);
        jpeg_destroy_decompress(&cinfo);
        free(rgb);
        free(out);
        double total = t2 - t0;
        if (total < best) best = total;
        sum += total;
        if (it == 0) {
            printf("    denom=1/%d out=%dx%d decode=%.0fms convert=%.0fms total=%.0fms\n",
                   denom, ow, oh, t1 - t0, t2 - t1, total);
        }
    }
    printf("  scale=1/%d avg=%.0fms best=%.0fms fps=%.2f out=%dx%d\n",
           denom, sum / loops, best, 1000.0 / (sum / loops), ow, oh);
    return 0;
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s jpeg... [--loops N] [--max-denom N]\n", argv[0]);
        return 1;
    }
    int loops = 3, max_denom = 8, min_denom = 1;
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--loops") && i + 1 < argc) loops = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--max-denom") && i + 1 < argc) max_denom = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--min-denom") && i + 1 < argc) min_denom = atoi(argv[++i]);
    }
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-' && strcmp(argv[i], "--loops") &&
            strcmp(argv[i], "--max-denom") && strcmp(argv[i], "--min-denom")) continue;
        if (argv[i][0] == '-') { i++; continue; }
        size_t len = 0;
        unsigned char *jpg = read_file(argv[i], &len);
        if (!jpg) { fprintf(stderr, "skip %s\n", argv[i]); continue; }
        printf("== %s (%zu bytes) ==\n", argv[i], len);
        for (int denom = min_denom; denom <= max_denom; denom *= 2) {
            int rc = run_one(argv[i], jpg, len, denom, loops);
            if (rc == -2) printf("  scale=1/%d OUT_OF_MEMORY\n", denom);
            if (rc == -1) printf("  scale=1/%d DECODE_ERROR\n", denom);
        }
        free(jpg);
    }
    return 0;
}
