#include "drm_ui.h"
#include "log.h"
#include "status.h"
#include "input.h"
#include "bambu_mqtt.h"
#include "camera.h"
#include "wifi.h"

#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#include <lvgl/lvgl.h>

#define UI_W 800
#define UI_H 1280

static struct {
    int fd;
    uint32_t conn;
    uint32_t crtc;
    uint32_t fb;
    uint32_t handle;
    uint32_t pitch;
    uint32_t cam_plane;
    uint32_t cam_fb[3];
    uint32_t cam_handle[3];
    uint32_t cam_pitch;
    uint8_t *cam_map[3];
    int cam_idx;
    int cam_ok;
    uint32_t win_plane;
    uint32_t win_fb;
    uint32_t win_handle;
    uint32_t win_pitch;
    uint8_t *win_map;
    int win_ok;
    int win_dirty;
    int cam_has_frame;
    int cam_timed_out;
    uint32_t width;
    uint32_t height;
    uint8_t *map;
    size_t map_size;
    lv_display_t *disp;
    lv_obj_t *scr;
    lv_obj_t *ui_root;
    lv_obj_t *state_lbl;
    lv_obj_t *printer_lbl;
    lv_obj_t *progress_lbl;
    lv_obj_t *remain_lbl;
    lv_obj_t *bar;
    lv_obj_t *temp_nozzle_lbl;
    lv_obj_t *temp_bed_lbl;
    lv_obj_t *temp_chamber_lbl;
    lv_obj_t *msg_lbl;
    lv_obj_t *link_lbl;
    lv_obj_t *net_lbl;
    lv_obj_t *win_root;
    lv_obj_t *win_name_lbl;
    lv_obj_t *win_state_lbl;
    lv_obj_t *win_progress_lbl;
    lv_obj_t *win_remain_lbl;
    lv_obj_t *win_temp_lbl;
    lv_obj_t *win_link_lbl;
    lv_obj_t *cam_placeholder;
    lv_obj_t *cam_lbl;
    lv_obj_t *diag_lbl;
    lv_obj_t *win_cam_lbl;
    lv_obj_t *win_diag_lbl;
    int ready;
} U = { .fd = -1 };

static lv_font_t *g_font_small;
static lv_font_t *g_font_large;
static lv_font_t *g_font_xl;

static lv_obj_t *btn_pause;
static lv_obj_t *btn_stop;
static lv_obj_t *btn_light;
static int g_light_on;
static int g_keys_enabled = 1;
static int g_rotation;
static char g_window_corner[8] = "tr";
static int g_camera_expected = 1;
static int win_panel_x(void);
static int win_panel_y(void);
static int g_stop_confirm;
static lv_timer_t *g_stop_timer;

static uint32_t cam_seq;
static uint32_t fps_last_ms;
static unsigned long fps_last_frames;
static int fps_x10;

static uint32_t tick_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void write_file_best_effort(const char *path, const char *value)
{
    int fd = open(path, O_WRONLY);
    if (fd < 0) return;
    (void)write(fd, value, strlen(value));
    close(fd);
}

static int find_connector(drmModeRes *res)
{
    int fallback = -1;
    for (int i = 0; i < res->count_connectors; i++) {
        drmModeConnector *conn = drmModeGetConnector(U.fd, res->connectors[i]);
        if (!conn) continue;
        if (fallback < 0) fallback = i;
        if (conn->connection == DRM_MODE_CONNECTED && conn->count_modes > 0) {
            U.conn = conn->connector_id;
            U.width = conn->modes[0].hdisplay;
            U.height = conn->modes[0].vdisplay;
            drmModeFreeConnector(conn);
            return 0;
        }
        drmModeFreeConnector(conn);
    }
    if (fallback >= 0) {
        drmModeConnector *conn = drmModeGetConnector(U.fd, res->connectors[fallback]);
        if (conn && conn->count_modes > 0) {
            U.conn = conn->connector_id;
            U.width = conn->modes[0].hdisplay;
            U.height = conn->modes[0].vdisplay;
            drmModeFreeConnector(conn);
            return 0;
        }
        if (conn) drmModeFreeConnector(conn);
    }
    return -1;
}

static int find_crtc(drmModeRes *res, uint32_t conn_id)
{
    drmModeConnector *conn = drmModeGetConnector(U.fd, conn_id);
    if (!conn) return -1;

    if (conn->encoder_id) {
        drmModeEncoder *enc = drmModeGetEncoder(U.fd, conn->encoder_id);
        if (enc) {
            U.crtc = enc->crtc_id;
            drmModeFreeEncoder(enc);
            if (U.crtc) {
                drmModeFreeConnector(conn);
                return 0;
            }
        }
    }

    for (int i = 0; i < conn->count_encoders; i++) {
        drmModeEncoder *enc = drmModeGetEncoder(U.fd, conn->encoders[i]);
        if (!enc) continue;
        if (enc->crtc_id) {
            U.crtc = enc->crtc_id;
            drmModeFreeEncoder(enc);
            drmModeFreeConnector(conn);
            return 0;
        }
        drmModeFreeEncoder(enc);
    }
    drmModeFreeConnector(conn);

    if (res->count_crtcs > 0) {
        U.crtc = res->crtcs[0];
        return 0;
    }
    return -1;
}

static int plane_get_type(uint32_t plane_id, uint64_t *type)
{
    drmModeObjectProperties *props =
        drmModeObjectGetProperties(U.fd, plane_id, DRM_MODE_OBJECT_PLANE);
    if (!props) return -1;
    int found = -1;
    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyPtr prop = drmModeGetProperty(U.fd, props->props[i]);
        if (!prop) continue;
        if (!strcmp(prop->name, "type")) {
            *type = props->prop_values[i];
            found = 0;
        }
        drmModeFreeProperty(prop);
        if (found == 0) break;
    }
    drmModeFreeObjectProperties(props);
    return found;
}

static int plane_supports_format(uint32_t plane_id, uint32_t format)
{
    drmModePlane *p = drmModeGetPlane(U.fd, plane_id);
    if (!p) return 0;
    int ok = 0;
    for (uint32_t i = 0; i < p->count_formats; i++) {
        if (p->formats[i] == format) { ok = 1; break; }
    }
    drmModeFreePlane(p);
    return ok;
}

static int alloc_dumb_fb(int w, int h, uint32_t *handle, uint32_t *fb,
                         uint8_t **map, uint32_t *pitch)
{
    struct drm_mode_create_dumb create = {
        .width = (uint32_t)w,
        .height = (uint32_t)h,
        .bpp = 16,
    };
    if (drmIoctl(U.fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) != 0)
        return -1;
    *handle = create.handle;
    *pitch = create.pitch;
    struct drm_mode_map_dumb m = { .handle = create.handle };
    if (drmIoctl(U.fd, DRM_IOCTL_MODE_MAP_DUMB, &m) != 0)
        return -1;
    void *p = mmap(NULL, create.size, PROT_READ | PROT_WRITE, MAP_SHARED,
                   U.fd, m.offset);
    if (p == MAP_FAILED)
        return -1;
    *map = p;
    memset(p, 0, create.size);
    return drmModeAddFB(U.fd, w, h, 16, 16, create.pitch, create.handle, fb);
}

static int alloc_dumb_fb_argb(int w, int h, uint32_t *handle, uint32_t *fb,
                              uint8_t **map, uint32_t *pitch)
{
    struct drm_mode_create_dumb create = {
        .width = (uint32_t)w,
        .height = (uint32_t)h,
        .bpp = 32,
    };
    if (drmIoctl(U.fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) != 0)
        return -1;
    *handle = create.handle;
    *pitch = create.pitch;
    struct drm_mode_map_dumb m = { .handle = create.handle };
    if (drmIoctl(U.fd, DRM_IOCTL_MODE_MAP_DUMB, &m) != 0)
        return -1;
    void *p = mmap(NULL, create.size, PROT_READ | PROT_WRITE, MAP_SHARED,
                   U.fd, m.offset);
    if (p == MAP_FAILED)
        return -1;
    *map = p;
    memset(p, 0, create.size);
    uint32_t handles[4] = { create.handle, 0, 0, 0 };
    uint32_t pitches[4] = { create.pitch, 0, 0, 0 };
    uint32_t offsets[4] = { 0, 0, 0, 0 };
    return drmModeAddFB2(U.fd, w, h, DRM_FORMAT_ARGB8888,
                         handles, pitches, offsets, fb, 0);
}

static int collect_overlays_format(uint32_t format, uint32_t *out, int max)
{
    drmModePlaneRes *pres = drmModeGetPlaneResources(U.fd);
    if (!pres) return 0;
    drmModeRes *res = drmModeGetResources(U.fd);
    if (!res) {
        drmModeFreePlaneResources(pres);
        return 0;
    }
    int crtc_idx = -1;
    for (int i = 0; i < res->count_crtcs; i++)
        if (res->crtcs[i] == U.crtc) crtc_idx = i;
    drmModeFreeResources(res);
    if (crtc_idx < 0) {
        drmModeFreePlaneResources(pres);
        return 0;
    }

    int n = 0;
    for (uint32_t i = 0; i < pres->count_planes && n < max; i++) {
        uint32_t id = pres->planes[i];
        drmModePlane *p = drmModeGetPlane(U.fd, id);
        if (!p) continue;
        int possible = (p->possible_crtcs & (1u << crtc_idx)) != 0;
        drmModeFreePlane(p);
        if (!possible || !plane_supports_format(id, format)) continue;
        uint64_t type = 0;
        if (plane_get_type(id, &type) == 0 && type == DRM_PLANE_TYPE_OVERLAY)
            out[n++] = id;
    }
    drmModeFreePlaneResources(pres);
    return n;
}

static int collect_overlays(uint32_t *out, int max)
{
    return collect_overlays_format(DRM_FORMAT_RGB565, out, max);
}

static void set_plane_alpha_prop(uint32_t id, uint8_t alpha)
{
    drmModeObjectProperties *props =
        drmModeObjectGetProperties(U.fd, id, DRM_MODE_OBJECT_PLANE);
    if (!props) return;
    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyPtr prop = drmModeGetProperty(U.fd, props->props[i]);
        if (prop && !strcmp(prop->name, "alpha"))
            drmModeObjectSetProperty(U.fd, id, DRM_MODE_OBJECT_PLANE,
                                     prop->prop_id, (uint64_t)alpha * 0x101);
        if (prop) drmModeFreeProperty(prop);
    }
    drmModeFreeObjectProperties(props);
}

static void set_plane_zpos(uint32_t id, int z)
{
    drmModeObjectProperties *props =
        drmModeObjectGetProperties(U.fd, id, DRM_MODE_OBJECT_PLANE);
    if (!props) return;
    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyPtr prop = drmModeGetProperty(U.fd, props->props[i]);
        if (prop && !strcmp(prop->name, "zpos"))
            drmModeObjectSetProperty(U.fd, id, DRM_MODE_OBJECT_PLANE,
                                     prop->prop_id, (uint64_t)z);
        if (prop) drmModeFreeProperty(prop);
    }
    drmModeFreeObjectProperties(props);
}

static int setup_camera_plane(void)
{
    if (!g_camera_expected) {
        BAMBU_LOGI("camera=0，跳过摄像头/浮窗图层");
        return -1;
    }
    uint32_t overlays[4] = {0};
    int n = collect_overlays(overlays, 4);
    if (n < 1) {
        BAMBU_LOGW("没有找到可用的 RGB565 overlay plane，摄像头继续软件直写");
        return -1;
    }
    uint32_t win_overlays[4] = {0};
    int wn = collect_overlays_format(DRM_FORMAT_ARGB8888, win_overlays, 4);

    int landscape = (g_rotation == 90 || g_rotation == 270);
    int cw = 800, ch = landscape ? 1280 : 600;

    for (int i = 0; i < 3; i++) {
        if (alloc_dumb_fb(cw, ch, &U.cam_handle[i], &U.cam_fb[i],
                          &U.cam_map[i], &U.cam_pitch) != 0)
            return -1;
    }
    U.cam_plane = overlays[0];
    /* 首帧到达前不激活 camera plane，让主屏占位可见；camera_plane_push() 再上屏 */
    set_plane_zpos(U.cam_plane, 1);
    U.cam_idx = 1;
    U.cam_ok = 1;

    if (landscape) {
        U.win_plane = 0;
        for (int i = 0; i < wn; i++) {
            if (win_overlays[i] != U.cam_plane) {
                U.win_plane = win_overlays[i];
                break;
            }
        }
        if (!U.win_plane) {
            BAMBU_LOGW("没有可用的 ARGB8888 overlay plane，横屏浮窗无法启用");
            return 0;
        }
        if (alloc_dumb_fb_argb(260, 360, &U.win_handle, &U.win_fb,
                               &U.win_map, &U.win_pitch) != 0)
            return 0;
        if (drmModeSetPlane(U.fd, U.win_plane, U.crtc, U.win_fb, 0,
                            win_panel_x(), win_panel_y(), 260, 360,
                            0, 0, 260 << 16, 360 << 16) != 0) {
            BAMBU_LOGW("drmModeSetPlane(window) 失败");
            return 0;
        }
        set_plane_zpos(U.win_plane, 2);
        set_plane_alpha_prop(U.win_plane, 255);
        U.win_ok = 1;
        BAMBU_LOGI("横屏图层：camera plane=%u RGB565，window plane=%u ARGB8888",
                   U.cam_plane, U.win_plane);
    } else {
        BAMBU_LOGI("摄像头硬件图层已启用：plane=%u，RGB565", U.cam_plane);
    }
    return 0;
}

static int camera_plane_push(const uint16_t *src)
{
    if (!U.cam_ok || !src) return -1;
    int idx = U.cam_idx;
    U.cam_idx = (U.cam_idx + 1) % 3;
    uint8_t *dst = U.cam_map[idx];
    if (!dst) return -1;

    if (g_rotation == 90 || g_rotation == 270) {
        uint16_t *out = (uint16_t *)dst;
        for (int py = 0; py < 1280; py++) {
            for (int px = 0; px < 800; px++) {
                int lx, ly;
                if (g_rotation == 90) {
                    lx = py;
                    ly = 799 - px;
                } else {
                    lx = 1279 - py;
                    ly = px;
                }
                int sx = lx * 800 / 1280;
                int sy = (ly + 80) * 600 / 960;
                if (sx < 0) sx = 0;
                if (sx > 799) sx = 799;
                if (sy < 0) sy = 0;
                if (sy > 599) sy = 599;
                out[(size_t)py * 800 + px] = src[(size_t)sy * 800 + sx];
            }
        }
        if (drmModeSetPlane(U.fd, U.cam_plane, U.crtc, U.cam_fb[idx], 0,
                            0, 0, 800, 1280,
                            0, 0, 800 << 16, 1280 << 16) != 0)
            return -1;
        return 0;
    }

    if (g_rotation == 180) {
        for (int y = 0; y < 600; y++) {
            const uint16_t *row = src + (size_t)y * 800;
            uint16_t *out = (uint16_t *)(dst + (size_t)(599 - y) * U.cam_pitch);
            for (int x = 0; x < 800; x++)
                out[799 - x] = row[x];
        }
    } else {
        for (int y = 0; y < 600; y++)
            memcpy(dst + (size_t)y * U.cam_pitch, src + (size_t)y * 800, 800 * 2);
    }
    if (drmModeSetPlane(U.fd, U.cam_plane, U.crtc, U.cam_fb[idx], 0,
                        0, 190, 800, 600,
                        0, 0, 800 << 16, 600 << 16) != 0)
        return -1;
    return 0;
}

static void copy_window_plane(void)
{
    if (!U.win_ok || !U.win_map || !U.win_root) return;

    lv_draw_buf_t *snap = lv_snapshot_take(U.win_root, LV_COLOR_FORMAT_ARGB8888);
    if (!snap || !snap->data) {
        BAMBU_LOGW("浮窗 ARGB 快照失败");
        if (snap) lv_draw_buf_destroy(snap);
        return;
    }

    uint32_t sw = snap->header.w;
    uint32_t sh = snap->header.h;
    uint32_t sstride = snap->header.stride / 4;
    const uint32_t *src = (const uint32_t *)snap->data;
    uint32_t *dst = (uint32_t *)U.win_map;
    uint32_t dstride = U.win_pitch / 4;

    for (int y = 0; y < 360; y++) {
        for (int x = 0; x < 260; x++) {
            int sx, sy;
            if (g_rotation == 90) {
                sx = y;
                sy = (int)sh - 1 - x;
            } else {
                sx = (int)sw - 1 - y;
                sy = x;
            }
            uint32_t pixel = 0;
            if (sx >= 0 && sx < (int)sw && sy >= 0 && sy < (int)sh)
                pixel = src[(size_t)sy * sstride + sx];
            dst[(size_t)y * dstride + x] = pixel;
        }
    }
    lv_draw_buf_destroy(snap);

    drmModeSetPlane(U.fd, U.win_plane, U.crtc, U.win_fb, 0,
                    win_panel_x(), win_panel_y(), 260, 360,
                    0, 0, 260 << 16, 360 << 16);
}

static int drm_setup(void)
{
    U.fd = open("/dev/dri/card0", O_RDWR | O_CLOEXEC);
    if (U.fd < 0) {
        BAMBU_LOGE("无法打开 /dev/dri/card0，屏幕上不显示状态（仍会写日志）");
        return -1;
    }

    drmModeRes *res = drmModeGetResources(U.fd);
    if (!res) {
        BAMBU_LOGE("读取 DRM 资源失败");
        close(U.fd);
        U.fd = -1;
        return -1;
    }

    if (find_connector(res) != 0 || find_crtc(res, U.conn) != 0) {
        BAMBU_LOGE("找不到已连接的屏幕/CRTC");
        drmModeFreeResources(res);
        close(U.fd);
        U.fd = -1;
        return -1;
    }
    drmModeFreeResources(res);

    /* 让内核把 U-Boot splash 的保留显存交还出来，再接管 CRTC */
    write_file_best_effort("/sys/kernel/srgn_splash/release", "1");
    usleep(200 * 1000);

    struct drm_mode_create_dumb create = {
        .width = U.width,
        .height = U.height,
        .bpp = 16,
    };
    if (drmIoctl(U.fd, DRM_IOCTL_MODE_CREATE_DUMB, &create) != 0) {
        BAMBU_LOGE("创建 DRM dumb buffer 失败（%ux%u）", U.width, U.height);
        close(U.fd);
        U.fd = -1;
        return -1;
    }
    U.handle = create.handle;
    U.pitch = create.pitch;
    U.map_size = create.size;

    if (drmModeAddFB(U.fd, U.width, U.height, 16, 16, U.pitch, U.handle, &U.fb) != 0) {
        BAMBU_LOGE("drmModeAddFB 失败（RGB565）");
        close(U.fd);
        U.fd = -1;
        return -1;
    }

    struct drm_mode_map_dumb map = { .handle = U.handle };
    if (drmIoctl(U.fd, DRM_IOCTL_MODE_MAP_DUMB, &map) != 0) {
        BAMBU_LOGE("映射 DRM dumb buffer 失败");
        close(U.fd);
        U.fd = -1;
        return -1;
    }
    U.map = mmap(NULL, U.map_size, PROT_READ | PROT_WRITE, MAP_SHARED,
                 U.fd, map.offset);
    if (U.map == MAP_FAILED) {
        BAMBU_LOGE("mmap DRM buffer 失败");
        U.map = NULL;
        close(U.fd);
        U.fd = -1;
        return -1;
    }
    memset(U.map, 0, U.map_size);

    drmModeConnector *conn = drmModeGetConnector(U.fd, U.conn);
    if (!conn) {
        BAMBU_LOGE("读取 connector 失败");
        return -1;
    }
    drmModeModeInfo mode = conn->modes[0];
    drmModeFreeConnector(conn);

    if (drmModeSetCrtc(U.fd, U.crtc, U.fb, 0, 0, &U.conn, 1, &mode) != 0) {
        BAMBU_LOGE("drmModeSetCrtc 失败，屏幕暂时不能显示 Bambu 面板");
        return -1;
    }

    if (setup_camera_plane() != 0)
        BAMBU_LOGW("摄像头独立图层不可用，回退软件直写");

    BAMBU_LOGI("DRM 初始化完成：%ux%u，已接管屏幕", U.width, U.height);
    return 0;
}

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    if (!U.map) {
        lv_display_flush_ready(disp);
        return;
    }
    int32_t w = lv_area_get_width(area);
    int32_t h = lv_area_get_height(area);
    for (int32_t y = 0; y < h; y++) {
        uint8_t *dst = U.map + (size_t)(area->y1 + y) * U.pitch +
                       (size_t)area->x1 * 2;
        memcpy(dst, px_map + (size_t)y * w * 2, (size_t)w * 2);
    }
    lv_display_flush_ready(disp);
}

static void ui_timer_cb(lv_timer_t *t)
{
    (void)t;
    bambu_status_t st;
    bambu_status_get(&st);

    if (st.printer_name[0])
        lv_label_set_text(U.printer_lbl, st.printer_name);
    else
        lv_label_set_text(U.printer_lbl, "未配置打印机");

    lv_label_set_text(U.state_lbl, st.state_cn[0] ? st.state_cn : "未知");
    lv_bar_set_value(U.bar, st.progress, LV_ANIM_OFF);
    lv_label_set_text_fmt(U.progress_lbl, "%d%%", st.progress);

    char remain[64];
    if (st.remaining_min < 0)
        snprintf(remain, sizeof(remain), "剩余时间未知");
    else if (st.remaining_min < 60)
        snprintf(remain, sizeof(remain), "剩余 %d 分钟", st.remaining_min);
    else
        snprintf(remain, sizeof(remain), "剩余 %d 小时 %d 分钟",
                 st.remaining_min / 60, st.remaining_min % 60);
    lv_label_set_text(U.remain_lbl, remain);

    lv_label_set_text_fmt(U.temp_nozzle_lbl, "%.1f°C", st.nozzle_c);
    lv_label_set_text_fmt(U.temp_bed_lbl, "%.1f°C", st.bed_c);
    lv_label_set_text_fmt(U.temp_chamber_lbl, "%.1f°C", st.chamber_c);
    lv_label_set_text(U.msg_lbl, st.error ? st.message : "");
    lv_obj_set_style_text_color(U.msg_lbl,
        st.error ? lv_color_hex(0xFF5252) : lv_color_hex(0x90A4AE), 0);
    bambu_link_kind_t lk = bambu_mqtt_link_kind();
    if (U.win_root) {
        lv_label_set_text(U.win_name_lbl, st.printer_name[0] ? st.printer_name : "未配置");
        lv_label_set_text(U.win_state_lbl, st.state_cn[0] ? st.state_cn : "未知");
        lv_color_t wc = lv_color_hex(0xC0C0C0);
        if (st.error) wc = lv_color_hex(0xFF5252);
        else if (!strcasecmp(st.state, "RUNNING")) wc = lv_color_hex(0x00E676);
        else if (!strcasecmp(st.state, "PAUSE")) wc = lv_color_hex(0xFFB300);
        else if (!strcasecmp(st.state, "FINISH")) wc = lv_color_hex(0x40C4FF);
        lv_obj_set_style_text_color(U.win_state_lbl, wc, 0);
        lv_label_set_text_fmt(U.win_progress_lbl, "%d%%", st.progress);
        lv_label_set_text(U.win_remain_lbl, remain);
        lv_label_set_text_fmt(U.win_temp_lbl, "喷嘴 %.1f°C  热床 %.1f°C",
                              st.nozzle_c, st.bed_c);
        bambu_link_kind_t wlk = bambu_mqtt_link_kind();
        lv_color_t wlc = lv_color_hex(0x78909C);
        if (st.error) {
            lv_label_set_text(U.win_link_lbl, "配置错误");
            wlc = lv_color_hex(0xFF5252);
        } else {
            lv_label_set_text(U.win_link_lbl, bambu_mqtt_link_text());
            if (wlk == BAMBU_LINK_LAN) wlc = lv_color_hex(0x00E676);
            else if (wlk == BAMBU_LINK_CLOUD) wlc = lv_color_hex(0x40C4FF);
            else if (wlk == BAMBU_LINK_LAN_FAIL) wlc = lv_color_hex(0xFFB300);
        }
        lv_obj_set_style_text_color(U.win_link_lbl, wlc, 0);
        U.win_dirty = 1;
    }

    const char *cam_state = bambu_camera_state_text();
    bambu_camera_stats_t cst;
    bambu_camera_get_stats(&cst);
    if (U.cam_has_frame && cst.last_frame_age_s > 10) {
        U.cam_has_frame = 0;
        U.cam_timed_out = 1;
        if (U.cam_ok)
            drmModeSetPlane(U.fd, U.cam_plane, 0, 0, 0,
                            0, 0, 0, 0, 0, 0, 0, 0);
        BAMBU_LOGW("摄像头画面超时，隐藏视频层等待重连");
    }
    char age[24];
    if (cst.last_frame_age_s >= 0) snprintf(age, sizeof(age), "%lds", cst.last_frame_age_s);
    else snprintf(age, sizeof(age), "-");

    uint32_t now_ms = tick_ms();
    if (fps_last_ms && now_ms > fps_last_ms && cst.frames >= fps_last_frames) {
        uint32_t dt = now_ms - fps_last_ms;
        if (dt >= 1500) {
            fps_x10 = (int)((cst.frames - fps_last_frames) * 10000 / dt);
            fps_last_ms = now_ms;
            fps_last_frames = cst.frames;
        }
    } else {
        fps_last_ms = now_ms;
        fps_last_frames = cst.frames;
    }
    int rssi = bambu_wifi_rssi();
    char rssi_txt[16];
    if (rssi > -126) snprintf(rssi_txt, sizeof(rssi_txt), "%d dBm", rssi);
    else snprintf(rssi_txt, sizeof(rssi_txt), "--");

    if (U.net_lbl) {
        char ip[32];
        if (bambu_wifi_ip(ip, sizeof(ip)) == 0)
            lv_label_set_text_fmt(U.net_lbl, "%s\n%s", ip, rssi_txt);
        else
            lv_label_set_text(U.net_lbl, "无 IP");
    }
    if (U.diag_lbl)
        lv_label_set_text_fmt(U.diag_lbl, "帧 %lu  %d.%dfps  错 %lu  %s",
                              cst.frames, fps_x10 / 10, fps_x10 % 10,
                              cst.decode_errors + cst.connect_errors, rssi_txt);
    if (U.win_diag_lbl) {
        if (st.error) {
            lv_label_set_text(U.win_diag_lbl, st.message);
            lv_obj_set_style_text_color(U.win_diag_lbl, lv_color_hex(0xFF5252), 0);
        } else {
            lv_label_set_text_fmt(U.win_diag_lbl, "帧 %lu  %d.%dfps  %ddBm",
                                  cst.frames, fps_x10 / 10, fps_x10 % 10, rssi);
            lv_obj_set_style_text_color(U.win_diag_lbl, lv_color_hex(0x78909C), 0);
        }
        U.win_dirty = 1;
    }
    if (U.cam_placeholder) {
        if (!g_camera_expected) {
            lv_label_set_text(U.cam_placeholder, "云端状态\n摄像头未接入");
            lv_obj_remove_flag(U.cam_placeholder, LV_OBJ_FLAG_HIDDEN);
        } else if (!U.cam_has_frame) {
            if (strstr(cam_state, "失败") || strstr(cam_state, "中断")) {
                lv_label_set_text(U.cam_placeholder, "相机连接失败\n请检查网络/打印机");
                lv_obj_set_style_text_color(U.cam_placeholder, lv_color_hex(0xFF8A80), 0);
            } else if (U.cam_timed_out) {
                lv_label_set_text(U.cam_placeholder, "画面超时\n等待重连");
                lv_obj_set_style_text_color(U.cam_placeholder, lv_color_hex(0xFFB300), 0);
            } else {
                lv_label_set_text(U.cam_placeholder, "相机连接中…\n等待画面");
                lv_obj_set_style_text_color(U.cam_placeholder, lv_color_hex(0x90A4AE), 0);
            }
            lv_obj_remove_flag(U.cam_placeholder, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(U.cam_placeholder, LV_OBJ_FLAG_HIDDEN);
        }
    }
    if (U.cam_lbl) {
        lv_label_set_text_fmt(U.cam_lbl, "相机：%s", cam_state);
        lv_obj_set_style_text_color(U.cam_lbl,
            (strstr(cam_state, "实时") || strstr(cam_state, "已连接")) ?
                lv_color_hex(0x00E676) : lv_color_hex(0x78909C), 0);
    }
    if (U.win_cam_lbl) {
        lv_label_set_text_fmt(U.win_cam_lbl, "相机：%s", cam_state);
        lv_obj_set_style_text_color(U.win_cam_lbl,
            (strstr(cam_state, "实时") || strstr(cam_state, "已连接")) ?
                lv_color_hex(0x00E676) : lv_color_hex(0x90A4AE), 0);
        U.win_dirty = 1;
    }

    lv_label_set_text(U.link_lbl, bambu_mqtt_link_text());
    lv_color_t lc = lv_color_hex(0x78909C);
    if (lk == BAMBU_LINK_LAN) lc = lv_color_hex(0x00E676);
    else if (lk == BAMBU_LINK_CLOUD) lc = lv_color_hex(0x40C4FF);
    else if (lk == BAMBU_LINK_LAN_FAIL) lc = lv_color_hex(0xFFB300);
    lv_obj_set_style_text_color(U.link_lbl, lc, 0);

    uint16_t *cam_px = NULL;
    int cam_w = 0, cam_h = 0;
    uint32_t cam_new = 0;
    if (U.map && U.pitch >= 800 * 2 &&
        bambu_camera_get_preview(&cam_px, &cam_w, &cam_h, &cam_new) == 0 &&
        cam_new != cam_seq && cam_px) {
        if (cam_w == 800 && cam_h == 600) {
            if (camera_plane_push(cam_px) != 0) {
                /* 没有 overlay plane 时退回直写主扫描缓冲 */
                for (int y = 0; y < 600; y++) {
                    memcpy(U.map + (size_t)(190 + y) * U.pitch,
                           cam_px + (size_t)y * 800, 800 * 2);
                }
            }
            U.cam_has_frame = 1;
            U.cam_timed_out = 0;
        }
        cam_seq = cam_new;
    }

    lv_color_t color = lv_color_hex(0xC0C0C0);
    if (st.error) color = lv_color_hex(0xFF5252);
    else if (!strcasecmp(st.state, "RUNNING")) color = lv_color_hex(0x00E676);
    else if (!strcasecmp(st.state, "PAUSE")) color = lv_color_hex(0xFFB300);
    else if (!strcasecmp(st.state, "FINISH")) color = lv_color_hex(0x40C4FF);
    lv_obj_set_style_text_color(U.state_lbl, color, 0);

    if (btn_pause)
        lv_label_set_text(lv_obj_get_child(btn_pause, 0),
                          !strcasecmp(st.state, "PAUSE") ? "继续" : "暂停");
    if (btn_light)
        lv_label_set_text(lv_obj_get_child(btn_light, 0),
                          g_light_on ? "灯光 开" : "灯光 关");
}


enum {
    ACT_PAUSE = 1,
    ACT_STOP,
    ACT_LIGHT,
};

static void stop_reset_cb(lv_timer_t *t)
{
    (void)t;
    g_stop_confirm = 0;
    g_stop_timer = NULL;
    if (btn_stop)
        lv_label_set_text(lv_obj_get_child(btn_stop, 0), "停止");
}

static void btn_event_cb(lv_event_t *e)
{
    int act = (int)(intptr_t)lv_event_get_user_data(e);
    bambu_status_t st;
    bambu_status_get(&st);
    int rc = -1;
    const char *sent = NULL;

    switch (act) {
    case ACT_PAUSE:
        if (!strcasecmp(st.state, "PAUSE")) {
            rc = bambu_mqtt_print_cmd("resume", NULL);
            sent = "已发送继续";
        } else {
            rc = bambu_mqtt_print_cmd("pause", NULL);
            sent = "已发送暂停";
        }
        break;

    case ACT_STOP:
        if (!g_stop_confirm) {
            g_stop_confirm = 1;
            lv_label_set_text(lv_obj_get_child(btn_stop, 0), "确认停止");
            bambu_status_set_message("再按一次确认停止");
            if (g_stop_timer) lv_timer_del(g_stop_timer);
            g_stop_timer = lv_timer_create(stop_reset_cb, 3000, NULL);
            if (g_stop_timer)
                lv_timer_set_repeat_count(g_stop_timer, 1);
            return;
        }
        if (g_stop_timer) {
            lv_timer_del(g_stop_timer);
            g_stop_timer = NULL;
        }
        g_stop_confirm = 0;
        lv_label_set_text(lv_obj_get_child(btn_stop, 0), "停止");
        rc = bambu_mqtt_print_cmd("stop", NULL);
        sent = "已发送停止";
        break;

    case ACT_LIGHT:
        g_light_on = !g_light_on;
        rc = bambu_mqtt_set_light(g_light_on);
        sent = g_light_on ? "已发送灯光开" : "已发送灯光关";
        break;

    default:
        break;
    }

    if (rc == 0)
        bambu_status_set_message(sent ? sent : "命令已发送");
    else
        bambu_status_set_message("未连接打印机，命令未发送");
}

static lv_obj_t *make_button(lv_obj_t *parent, const char *text, int x, int act)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_size(b, 160, 76);
    lv_obj_set_pos(b, x, 1110);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x101820), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_30, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x8AA0A8), 0);
    lv_obj_set_style_border_opa(b, LV_OPA_60, 0);
    lv_obj_set_style_border_width(b, 1, 0);
    lv_obj_set_style_border_color(b, lv_color_hex(0x00E676), LV_STATE_FOCUSED);
    lv_obj_set_style_border_width(b, 3, LV_STATE_FOCUSED);
    lv_obj_set_style_border_opa(b, LV_OPA_COVER, LV_STATE_FOCUSED);

    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_font(l, g_font_small, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(0xE8F5F2), 0);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, btn_event_cb, LV_EVENT_CLICKED, (void *)(intptr_t)act);
    return b;
}

static lv_obj_t *make_temp_card(lv_obj_t *parent, int x, const char *caption,
                                lv_obj_t **value)
{
    lv_obj_t *card = lv_obj_create(parent);
    lv_obj_set_size(card, 232, 150);
    lv_obj_set_pos(card, x, 975);
    lv_obj_set_style_radius(card, 12, 0);
    lv_obj_set_style_bg_color(card, lv_color_hex(0x16242C), 0);
    lv_obj_set_style_bg_opa(card, LV_OPA_60, 0);
    lv_obj_set_style_border_color(card, lv_color_hex(0x28424C), 0);
    lv_obj_set_style_border_width(card, 1, 0);

    lv_obj_t *cap = lv_label_create(card);
    lv_label_set_text(cap, caption);
    lv_obj_set_style_text_font(cap, g_font_small, 0);
    lv_obj_set_style_text_color(cap, lv_color_hex(0x90A4AE), 0);
    lv_obj_align(cap, LV_ALIGN_TOP_MID, 0, 16);

    lv_obj_t *v = lv_label_create(card);
    lv_label_set_text(v, "0.0°C");
    lv_obj_set_style_text_font(v, g_font_large, 0);
    lv_obj_set_style_text_color(v, lv_color_hex(0xE8F5F2), 0);
    lv_obj_align(v, LV_ALIGN_CENTER, 0, 12);
    *value = v;
    return card;
}

static int win_corner_is(const char *v)
{
    return !strcasecmp(g_window_corner, v);
}

static int win_panel_x(void)
{
    if (g_rotation == 90)
        return (win_corner_is("tl") || win_corner_is("bl")) ? 20 : 520;
    return (win_corner_is("tr") || win_corner_is("br")) ? 20 : 520;
}

static int win_panel_y(void)
{
    if (g_rotation == 90)
        return (win_corner_is("br") || win_corner_is("bl")) ? 20 : 900;
    return (win_corner_is("br") || win_corner_is("bl")) ? 900 : 20;
}

static void build_ui(void)
{
    U.scr = lv_screen_active();
    lv_obj_set_style_bg_color(U.scr, lv_color_hex(0x101418), 0);
    lv_obj_set_style_bg_opa(U.scr, LV_OPA_COVER, 0);

    U.ui_root = lv_obj_create(U.scr);
    lv_obj_set_size(U.ui_root, UI_W, UI_H);
    lv_obj_set_pos(U.ui_root, 0, 0);
    lv_obj_set_style_bg_opa(U.ui_root, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(U.ui_root, 0, 0);
    lv_obj_set_style_pad_all(U.ui_root, 0, 0);
    lv_obj_remove_flag(U.ui_root, LV_OBJ_FLAG_SCROLLABLE);

    if (g_rotation == 180) {
        lv_obj_set_style_transform_pivot_x(U.ui_root, UI_W / 2, 0);
        lv_obj_set_style_transform_pivot_y(U.ui_root, UI_H / 2, 0);
        lv_obj_set_style_transform_rotation(U.ui_root, 1800, 0);
        BAMBU_LOGI("UI 按 180° 方向绘制");
    } else if (g_rotation == 90 || g_rotation == 270) {
        BAMBU_LOGI("横屏浮窗模式：rotation=%d", g_rotation);
    }

    /* 放在 U.scr 而不是 ui_root：横屏会隐藏 ui_root，但占位仍要可见 */
    U.cam_placeholder = lv_label_create(U.scr);
    lv_label_set_text(U.cam_placeholder, "云端状态\n摄像头未接入");
    lv_obj_set_style_text_font(U.cam_placeholder, g_font_large, 0);
    lv_obj_set_style_text_color(U.cam_placeholder, lv_color_hex(0x607D8B), 0);
    lv_obj_set_style_text_align(U.cam_placeholder, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(U.cam_placeholder, LV_ALIGN_CENTER, 0, 40);
    if (g_camera_expected)
        lv_obj_add_flag(U.cam_placeholder, LV_OBJ_FLAG_HIDDEN);

    lv_obj_t *title = lv_label_create(U.ui_root);
    lv_label_set_text(title, "bambulab");
    lv_obj_set_style_text_font(title, g_font_large, 0);
    lv_obj_set_style_text_color(title, lv_color_hex(0x80CBC4), 0);
    lv_obj_align(title, LV_ALIGN_TOP_MID, 0, 24);

    U.printer_lbl = lv_label_create(U.ui_root);
    lv_label_set_text(U.printer_lbl, "未配置打印机");
    lv_obj_set_style_text_font(U.printer_lbl, g_font_small, 0);
    lv_obj_set_style_text_color(U.printer_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_align(U.printer_lbl, LV_ALIGN_TOP_MID, 0, 72);

    U.state_lbl = lv_label_create(U.ui_root);
    lv_label_set_text(U.state_lbl, "离线");
    lv_obj_set_style_text_font(U.state_lbl, g_font_large, 0);
    lv_obj_align(U.state_lbl, LV_ALIGN_TOP_MID, 0, 108);

    /* 摄像头主画面：直接写 DRM，y=190..790 */
    U.progress_lbl = lv_label_create(U.ui_root);
    lv_label_set_text(U.progress_lbl, "0%");
    lv_obj_set_style_text_font(U.progress_lbl, g_font_xl, 0);
    lv_obj_set_style_text_color(U.progress_lbl, lv_color_hex(0xFFFFFF), 0);
    lv_obj_set_pos(U.progress_lbl, 36, 800);

    U.remain_lbl = lv_label_create(U.ui_root);
    lv_label_set_text(U.remain_lbl, "剩余时间未知");
    lv_obj_set_style_text_font(U.remain_lbl, g_font_small, 0);
    lv_obj_set_style_text_color(U.remain_lbl, lv_color_hex(0xB0BEC5), 0);
    lv_obj_set_pos(U.remain_lbl, 40, 880);

    U.bar = lv_bar_create(U.ui_root);
    lv_obj_set_size(U.bar, 720, 10);
    lv_obj_set_pos(U.bar, 40, 925);
    lv_bar_set_range(U.bar, 0, 100);
    lv_obj_set_style_bg_color(U.bar, lv_color_hex(0x263238), LV_PART_MAIN);
    lv_obj_set_style_bg_color(U.bar, lv_color_hex(0x00C853), LV_PART_INDICATOR);

    make_temp_card(U.ui_root, 24, "喷嘴", &U.temp_nozzle_lbl);
    make_temp_card(U.ui_root, 284, "热床", &U.temp_bed_lbl);
    make_temp_card(U.ui_root, 544, "腔温", &U.temp_chamber_lbl);

    U.msg_lbl = lv_label_create(U.ui_root);
    lv_label_set_text(U.msg_lbl, "");
    lv_obj_set_style_text_font(U.msg_lbl, g_font_small, 0);
    lv_obj_set_style_text_color(U.msg_lbl, lv_color_hex(0x90A4AE), 0);
    lv_label_set_long_mode(U.msg_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_width(U.msg_lbl, 760);
    lv_obj_align(U.msg_lbl, LV_ALIGN_TOP_MID, 0, 1145);

    U.link_lbl = lv_label_create(U.ui_root);
    lv_label_set_text(U.link_lbl, "离线");
    lv_obj_set_style_text_font(U.link_lbl, g_font_small, 0);
    lv_obj_set_style_text_color(U.link_lbl, lv_color_hex(0xFFB300), 0);
    lv_obj_align(U.link_lbl, LV_ALIGN_BOTTOM_RIGHT, -20, -18);

    U.net_lbl = lv_label_create(U.ui_root);
    lv_label_set_text(U.net_lbl, "--");
    lv_obj_set_style_text_font(U.net_lbl, g_font_small, 0);
    lv_obj_set_style_text_color(U.net_lbl, lv_color_hex(0x607D8B), 0);
    lv_obj_set_style_text_align(U.net_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    lv_obj_align(U.net_lbl, LV_ALIGN_TOP_RIGHT, -20, 24);

    U.cam_lbl = lv_label_create(U.ui_root);
    lv_label_set_text(U.cam_lbl, "相机：未启动");
    lv_obj_set_style_text_font(U.cam_lbl, g_font_small, 0);
    lv_obj_set_style_text_color(U.cam_lbl, lv_color_hex(0x78909C), 0);
    lv_obj_align(U.cam_lbl, LV_ALIGN_BOTTOM_LEFT, 20, -18);

    U.diag_lbl = lv_label_create(U.ui_root);
    lv_label_set_text(U.diag_lbl, "帧 0  错 0  重连 0");
    lv_obj_set_style_text_font(U.diag_lbl, g_font_small, 0);
    lv_obj_set_style_text_color(U.diag_lbl, lv_color_hex(0x607D8B), 0);
    lv_obj_align(U.diag_lbl, LV_ALIGN_BOTTOM_MID, 0, -18);

    if (g_rotation == 90 || g_rotation == 270) {
        U.win_root = lv_obj_create(U.scr);
        lv_obj_set_size(U.win_root, 360, 260);
        lv_obj_set_pos(U.win_root, win_panel_x() - 50, win_panel_y() + 50);
        lv_obj_set_style_bg_color(U.win_root, lv_color_hex(0x101418), 0);
        lv_obj_set_style_bg_opa(U.win_root, LV_OPA_80, 0);
        lv_obj_set_style_border_color(U.win_root, lv_color_hex(0x35505A), 0);
        lv_obj_set_style_border_width(U.win_root, 2, 0);
        lv_obj_set_style_radius(U.win_root, 16, 0);
        lv_obj_set_style_pad_all(U.win_root, 10, 0);
        lv_obj_remove_flag(U.win_root, LV_OBJ_FLAG_SCROLLABLE);
        U.win_name_lbl = lv_label_create(U.win_root);
        lv_label_set_text(U.win_name_lbl, "未配置");
        lv_obj_set_style_text_font(U.win_name_lbl, g_font_small, 0);
        lv_obj_set_style_text_color(U.win_name_lbl, lv_color_hex(0xFFFFFF), 0);
        lv_obj_align(U.win_name_lbl, LV_ALIGN_TOP_MID, 0, 6);

        U.win_state_lbl = lv_label_create(U.win_root);
        lv_label_set_text(U.win_state_lbl, "离线");
        lv_obj_set_style_text_font(U.win_state_lbl, g_font_large, 0);
        lv_obj_align(U.win_state_lbl, LV_ALIGN_TOP_MID, 0, 36);

        U.win_progress_lbl = lv_label_create(U.win_root);
        lv_label_set_text(U.win_progress_lbl, "0%");
        lv_obj_set_style_text_font(U.win_progress_lbl, g_font_xl, 0);
        lv_obj_set_style_text_color(U.win_progress_lbl, lv_color_hex(0xFFFFFF), 0);
        lv_obj_align(U.win_progress_lbl, LV_ALIGN_TOP_LEFT, 8, 72);

        U.win_remain_lbl = lv_label_create(U.win_root);
        lv_label_set_text(U.win_remain_lbl, "剩余未知");
        lv_obj_set_style_text_font(U.win_remain_lbl, g_font_small, 0);
        lv_obj_set_style_text_color(U.win_remain_lbl, lv_color_hex(0xB0BEC5), 0);
        lv_obj_align(U.win_remain_lbl, LV_ALIGN_TOP_LEFT, 8, 146);

        U.win_temp_lbl = lv_label_create(U.win_root);
        lv_label_set_text(U.win_temp_lbl, "喷嘴 0.0°C  热床 0.0°C");
        lv_obj_set_style_text_font(U.win_temp_lbl, g_font_small, 0);
        lv_obj_set_style_text_color(U.win_temp_lbl, lv_color_hex(0xE0E0E0), 0);
        lv_obj_align(U.win_temp_lbl, LV_ALIGN_TOP_LEFT, 8, 176);

        U.win_cam_lbl = lv_label_create(U.win_root);
        lv_label_set_text(U.win_cam_lbl, "相机：未启动");
        lv_obj_set_style_text_font(U.win_cam_lbl, g_font_small, 0);
        lv_obj_set_style_text_color(U.win_cam_lbl, lv_color_hex(0x90A4AE), 0);
        lv_obj_align(U.win_cam_lbl, LV_ALIGN_TOP_LEFT, 8, 198);

        U.win_diag_lbl = lv_label_create(U.win_root);
        lv_label_set_text(U.win_diag_lbl, "帧 0  错 0");
        lv_obj_set_style_text_font(U.win_diag_lbl, g_font_small, 0);
        lv_obj_set_style_text_color(U.win_diag_lbl, lv_color_hex(0x78909C), 0);
        lv_label_set_long_mode(U.win_diag_lbl, LV_LABEL_LONG_DOT);
        lv_obj_set_width(U.win_diag_lbl, 230);
        lv_obj_align(U.win_diag_lbl, LV_ALIGN_TOP_LEFT, 8, 220);

        U.win_link_lbl = lv_label_create(U.win_root);
        lv_label_set_text(U.win_link_lbl, "离线");
        lv_obj_set_style_text_font(U.win_link_lbl, g_font_small, 0);
        lv_obj_align(U.win_link_lbl, LV_ALIGN_TOP_RIGHT, -6, 240);
        U.win_dirty = 1;
    }

    if (g_keys_enabled) {
        btn_pause = make_button(U.ui_root, "暂停", 24, ACT_PAUSE);
        btn_stop  = make_button(U.ui_root, "停止", 200, ACT_STOP);
        btn_light = make_button(U.ui_root, "灯光 关", 376, ACT_LIGHT);

        lv_group_t *group = lv_group_create();
        lv_group_set_wrap(group, true);
        lv_group_add_obj(group, btn_pause);
        lv_group_add_obj(group, btn_stop);
        lv_group_add_obj(group, btn_light);
        lv_group_focus_obj(btn_pause);
        if (!bambu_input_init(group))
            BAMBU_LOGW("按键导航不可用，控制按钮不响应按键");
    }

    if (g_rotation == 90 || g_rotation == 270) {
        /* 横屏时摄像头全屏，竖屏仪表盘完全被盖住；隐藏以省 CPU */
        lv_obj_add_flag(U.ui_root, LV_OBJ_FLAG_HIDDEN);
    }

    lv_timer_create(ui_timer_cb, 1000, NULL);
    ui_timer_cb(NULL);
}

void bambu_ui_set_keys_enabled(int enabled)
{
    g_keys_enabled = enabled ? 1 : 0;
}

void bambu_ui_set_camera_expected(int expected)
{
    g_camera_expected = expected ? 1 : 0;
}

void bambu_ui_set_window_corner(const char *corner)
{
    if (corner && (corner[0] == 't' || corner[0] == 'b') &&
        (corner[1] == 'r' || corner[1] == 'l'))
        snprintf(g_window_corner, sizeof(g_window_corner), "%s", corner);
}

void bambu_ui_set_rotation(int degrees)
{
    g_rotation = (degrees == 90 || degrees == 180 || degrees == 270) ? degrees : 0;
}

int bambu_ui_init(void)
{
    if (drm_setup() != 0) {
        U.ready = 0;
        return -1;
    }

    lv_init();
    lv_tick_set_cb(tick_ms);

    /* 系统共享字体：SourceHanSansSC 子集，包含 GB2312 + JIS X 0208 + 假名 */
    lv_freetype_init(1024);
    g_font_large = lv_freetype_font_create(
        "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf",
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 30, LV_FREETYPE_FONT_STYLE_NORMAL);
    g_font_small = lv_freetype_font_create(
        "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf",
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 20, LV_FREETYPE_FONT_STYLE_NORMAL);
    g_font_xl = lv_freetype_font_create(
        "/usr/share/fonts/epass/SourceHanSansSC-Regular.otf",
        LV_FREETYPE_FONT_RENDER_MODE_BITMAP, 64, LV_FREETYPE_FONT_STYLE_NORMAL);
    if (!g_font_large)
        g_font_large = (lv_font_t *)&lv_font_montserrat_16;
    if (!g_font_small)
        g_font_small = (lv_font_t *)&lv_font_montserrat_14;
    if (!g_font_xl)
        g_font_xl = (lv_font_t *)&lv_font_montserrat_16;
    BAMBU_LOGI("CJK 字体加载：%s",
               (g_font_large != (lv_font_t *)&lv_font_montserrat_16)
                   ? "SourceHanSansSC（FreeType）" : "Montserrat 回退");

    U.disp = lv_display_create((int32_t)U.width, (int32_t)U.height);
    if (!U.disp) {
        BAMBU_LOGE("创建 LVGL display 失败");
        U.ready = 0;
        return -1;
    }

    static uint8_t draw_buf[UI_W * 80 * 2];
    lv_display_set_buffers(U.disp, draw_buf, NULL, sizeof(draw_buf),
                           LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_color_format(U.disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_flush_cb(U.disp, flush_cb);
    lv_display_set_default(U.disp);

    build_ui();
    U.ready = 1;
    BAMBU_LOGI("Bambu 状态屏已启动（%ux%u）", U.width, U.height);
    return 0;
}

void bambu_ui_poll(void)
{
    if (!U.ready) return;
    lv_timer_handler();
    if (U.win_dirty) {
        copy_window_plane();
        U.win_dirty = 0;
    }
}

int bambu_ui_ready(void)
{
    return U.ready;
}

void bambu_ui_deinit(void)
{
    U.ready = 0;
    if (U.map) {
        munmap(U.map, U.map_size);
        U.map = NULL;
    }
    if (U.fb) drmModeRmFB(U.fd, U.fb);
    if (U.handle) {
        struct drm_mode_destroy_dumb destroy = { .handle = U.handle };
        drmIoctl(U.fd, DRM_IOCTL_MODE_DESTROY_DUMB, &destroy);
    }
    if (U.fd >= 0) close(U.fd);
    U.fd = -1;
}
