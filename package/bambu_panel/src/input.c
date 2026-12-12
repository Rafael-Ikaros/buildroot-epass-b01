#include "input.h"
#include "log.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

#define MAX_FDS 8

static int g_fds[MAX_FDS];
static int g_fd_count;
static lv_indev_t *g_indev;

static int has_nav_keys(int fd)
{
    unsigned long bits[(KEY_MAX + 1 + 8 * sizeof(unsigned long) - 1) /
                       (8 * sizeof(unsigned long))];
    memset(bits, 0, sizeof(bits));
    if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(bits)), bits) < 0)
        return 0;
    static const int keys[] = { KEY_0, KEY_1, KEY_2, KEY_3, KEY_4 };
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
        int key = keys[i];
        if (bits[key / (8 * sizeof(unsigned long))] &
            (1UL << (key % (8 * sizeof(unsigned long)))))
            return 1;
    }
    return 0;
}

static int map_key(uint16_t code)
{
    switch (code) {
    case KEY_1: return LV_KEY_LEFT;
    case KEY_2: return LV_KEY_RIGHT;
    case KEY_3: return LV_KEY_ENTER;
    case KEY_4: return LV_KEY_ESC;
    case KEY_0: return LV_KEY_END;
    default: return 0;
    }
}

static void read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    static int last_key;
    static int last_state = LV_INDEV_STATE_RELEASED;
    struct input_event ev;

    for (int i = 0; i < g_fd_count; i++) {
        while (read(g_fds[i], &ev, sizeof(ev)) == (ssize_t)sizeof(ev)) {
            if (ev.type != EV_KEY || ev.value == 2)
                continue;
            int key = map_key(ev.code);
            if (!key)
                continue;
            if (ev.value == 1) {
                const char *name = key == LV_KEY_LEFT ? "左" :
                                   key == LV_KEY_RIGHT ? "右" :
                                   key == LV_KEY_ENTER ? "确认" :
                                   key == LV_KEY_ESC ? "返回" : "Home";
                BAMBU_LOGI("按键按下：%s", name);
                last_key = key;
                last_state = LV_INDEV_STATE_PRESSED;
                data->key = key;
                data->state = LV_INDEV_STATE_PRESSED;
                return;
            }
            if (ev.value == 0) {
                last_state = LV_INDEV_STATE_RELEASED;
                data->key = last_key;
                data->state = LV_INDEV_STATE_RELEASED;
                return;
            }
        }
    }

    data->key = last_key;
    data->state = last_state;
}

lv_indev_t *bambu_input_init(lv_group_t *group)
{
    g_fd_count = 0;
    DIR *dir = opendir("/dev/input");
    if (!dir) {
        BAMBU_LOGE("无法打开 /dev/input，按键不可用");
        return NULL;
    }

    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL && g_fd_count < MAX_FDS) {
        if (strncmp(ent->d_name, "event", 5) != 0)
            continue;
        char path[320];
        snprintf(path, sizeof(path), "/dev/input/%s", ent->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK);
        if (fd < 0)
            continue;
        if (!has_nav_keys(fd)) {
            close(fd);
            continue;
        }
        g_fds[g_fd_count++] = fd;
        BAMBU_LOGI("按键设备已打开：%s", path);
    }
    closedir(dir);

    if (g_fd_count == 0) {
        BAMBU_LOGW("没有找到带 KEY_0..KEY_4 的按键设备");
        return NULL;
    }

    g_indev = lv_indev_create();
    lv_indev_set_type(g_indev, LV_INDEV_TYPE_ENCODER);
    lv_indev_set_read_cb(g_indev, read_cb);
    lv_indev_set_group(g_indev, group);
    return g_indev;
}

void bambu_input_deinit(void)
{
    for (int i = 0; i < g_fd_count; i++)
        close(g_fds[i]);
    g_fd_count = 0;
}
