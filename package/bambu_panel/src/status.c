#include "status.h"

#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static bambu_status_t g_st;

const char *bambu_state_cn(const char *state)
{
    if (!state) return "未知";
    if (!strcasecmp(state, "IDLE")) return "空闲";
    if (!strcasecmp(state, "PREPARE")) return "准备中";
    if (!strcasecmp(state, "RUNNING")) return "打印中";
    if (!strcasecmp(state, "PAUSE")) return "已暂停";
    if (!strcasecmp(state, "FINISH")) return "已完成";
    if (!strcasecmp(state, "FAILED")) return "失败";
    if (!strcasecmp(state, "SLICING")) return "切片中";
    if (!strcasecmp(state, "INIT")) return "初始化";
    if (!strcasecmp(state, "OFFLINE")) return "离线";
    return state;
}

void bambu_status_init(void)
{
    pthread_mutex_lock(&g_lock);
    memset(&g_st, 0, sizeof(g_st));
    strcpy(g_st.state, "OFFLINE");
    strcpy(g_st.state_cn, "离线");
    strcpy(g_st.message, "未连接");
    g_st.remaining_min = -1;
    g_st.updated = time(NULL);
    pthread_mutex_unlock(&g_lock);
}

void bambu_status_get(bambu_status_t *out)
{
    if (!out) return;
    pthread_mutex_lock(&g_lock);
    *out = g_st;
    pthread_mutex_unlock(&g_lock);
}

void bambu_status_set_connection(int connected, const char *message)
{
    pthread_mutex_lock(&g_lock);
    g_st.connected = connected;
    if (message) snprintf(g_st.message, sizeof(g_st.message), "%s", message);
    if (!connected) {
        strcpy(g_st.state, "OFFLINE");
        strcpy(g_st.state_cn, "离线");
    }
    g_st.updated = time(NULL);
    pthread_mutex_unlock(&g_lock);
}

void bambu_status_set_printer(const char *name, const char *serial, const char *ip)
{
    pthread_mutex_lock(&g_lock);
    if (name) snprintf(g_st.printer_name, sizeof(g_st.printer_name), "%s", name);
    if (serial) snprintf(g_st.serial, sizeof(g_st.serial), "%s", serial);
    if (ip) snprintf(g_st.ip, sizeof(g_st.ip), "%s", ip);
    g_st.updated = time(NULL);
    pthread_mutex_unlock(&g_lock);
}

void bambu_status_update(const char *state, int progress, int remaining_min,
                         float nozzle_c, float bed_c, float chamber_c,
                         const char *message)
{
    pthread_mutex_lock(&g_lock);
    if (state) {
        snprintf(g_st.state, sizeof(g_st.state), "%s", state);
        snprintf(g_st.state_cn, sizeof(g_st.state_cn), "%s", bambu_state_cn(state));
    }
    if (progress >= 0) g_st.progress = progress;
    if (remaining_min >= -1) g_st.remaining_min = remaining_min;
    if (nozzle_c > 0) g_st.nozzle_c = nozzle_c;
    if (bed_c > 0) g_st.bed_c = bed_c;
    if (chamber_c > 0) g_st.chamber_c = chamber_c;
    if (message) snprintf(g_st.message, sizeof(g_st.message), "%s", message);
    g_st.error = 0;
    g_st.updated = time(NULL);
    pthread_mutex_unlock(&g_lock);
}

void bambu_status_set_message(const char *message)
{
    if (!message) return;
    pthread_mutex_lock(&g_lock);
    snprintf(g_st.message, sizeof(g_st.message), "%s", message);
    g_st.updated = time(NULL);
    pthread_mutex_unlock(&g_lock);
}

void bambu_status_set_error(int error, const char *message)
{
    pthread_mutex_lock(&g_lock);
    g_st.error = error ? error : 1;
    if (message) snprintf(g_st.message, sizeof(g_st.message), "%s", message);
    strcpy(g_st.state, "ERROR");
    strcpy(g_st.state_cn, "错误");
    g_st.updated = time(NULL);
    pthread_mutex_unlock(&g_lock);
}

static void fmt_remaining(int minutes, char *out, size_t cap)
{
    if (minutes < 0) {
        snprintf(out, cap, "未知");
        return;
    }
    if (minutes < 60) {
        snprintf(out, cap, "%d 分钟", minutes);
        return;
    }
    snprintf(out, cap, "%d 小时 %d 分钟", minutes / 60, minutes % 60);
}

int bambu_status_write_file(const char *path)
{
    if (!path) return -1;
    bambu_status_t st;
    bambu_status_get(&st);

    char tmp[300];
    snprintf(tmp, sizeof(tmp), "%s.tmp", path);
    FILE *fp = fopen(tmp, "w");
    if (!fp) return -1;

    char remaining[64];
    fmt_remaining(st.remaining_min, remaining, sizeof(remaining));

    struct tm tm;
    localtime_r(&st.updated, &tm);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);

    fprintf(fp, "Bambu Lab 面板状态\n");
    fprintf(fp, "更新时间: %s\n", stamp);
    fprintf(fp, "打印机: %s\n", st.printer_name[0] ? st.printer_name : "未命名");
    fprintf(fp, "序列号: %s\n", st.serial[0] ? st.serial : "未设置");
    fprintf(fp, "地址: %s\n", st.ip[0] ? st.ip : "未设置");
    fprintf(fp, "连接: %s\n", st.connected ? "已连接" : "未连接");
    fprintf(fp, "状态: %s（%s）\n", st.state_cn, st.state);
    fprintf(fp, "进度: %d%%\n", st.progress);
    fprintf(fp, "剩余: %s\n", remaining);
    fprintf(fp, "喷嘴: %.1f°C\n", st.nozzle_c);
    fprintf(fp, "热床: %.1f°C\n", st.bed_c);
    fprintf(fp, "腔温: %.1f°C\n", st.chamber_c);
    fprintf(fp, "消息: %s\n", st.message);
    fflush(fp);
    fclose(fp);
    if (rename(tmp, path) != 0) {
        unlink(tmp);
        return -1;
    }
    return 0;
}
