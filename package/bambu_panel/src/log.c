#include "log.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>

#define LOG_MAX_BYTES (512 * 1024)
#define LOG_BACKUPS 3

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static FILE *g_fp;
static char g_path[256];
static bambu_log_level_t g_level = BAMBU_LOG_INFO;

static const char *level_name(bambu_log_level_t level)
{
    switch (level) {
    case BAMBU_LOG_DEBUG: return "DEBUG";
    case BAMBU_LOG_INFO:  return "INFO";
    case BAMBU_LOG_WARN:  return "WARN";
    case BAMBU_LOG_ERROR: return "ERROR";
    default:              return "?";
    }
}

bambu_log_level_t bambu_log_level_from_string(const char *level)
{
    if (!level) return BAMBU_LOG_INFO;
    if (!strcasecmp(level, "debug")) return BAMBU_LOG_DEBUG;
    if (!strcasecmp(level, "warn"))  return BAMBU_LOG_WARN;
    if (!strcasecmp(level, "error")) return BAMBU_LOG_ERROR;
    return BAMBU_LOG_INFO;
}

const char *bambu_log_level_name(bambu_log_level_t level)
{
    return level_name(level);
}

void bambu_log_set_level(const char *level)
{
    pthread_mutex_lock(&g_lock);
    g_level = bambu_log_level_from_string(level);
    pthread_mutex_unlock(&g_lock);
}

static void rotate_locked(void)
{
    if (!g_fp) return;
    long pos = ftell(g_fp);
    if (pos < LOG_MAX_BYTES) return;

    fclose(g_fp);
    g_fp = NULL;

    char oldp[300], newp[300];
    for (int i = LOG_BACKUPS - 1; i >= 1; i--) {
        snprintf(oldp, sizeof(oldp), "%s.%d", g_path, i);
        snprintf(newp, sizeof(newp), "%s.%d", g_path, i + 1);
        rename(oldp, newp);
    }
    snprintf(oldp, sizeof(oldp), "%s", g_path);
    snprintf(newp, sizeof(newp), "%s.1", g_path);
    rename(oldp, newp);
    g_fp = fopen(g_path, "a");
}

int bambu_log_init(const char *path, const char *level)
{
    pthread_mutex_lock(&g_lock);
    if (g_fp) {
        fclose(g_fp);
        g_fp = NULL;
    }
    snprintf(g_path, sizeof(g_path), "%s", path ? path : "/assets/bambulab.log");
    g_level = bambu_log_level_from_string(level);
    g_fp = fopen(g_path, "a");
    int ok = g_fp != NULL;
    pthread_mutex_unlock(&g_lock);

    if (!ok) {
        fprintf(stderr, "bambu_panel: 无法打开日志 %s\n", g_path);
        return -1;
    }
    return 0;
}

void bambu_log_close(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_fp) {
        fflush(g_fp);
        fclose(g_fp);
        g_fp = NULL;
    }
    pthread_mutex_unlock(&g_lock);
}

void bambu_log(bambu_log_level_t level, const char *fmt, ...)
{
    char msg[1024];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    struct tm tm;
    localtime_r(&ts.tv_sec, &tm);
    char stamp[32];
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &tm);

    pthread_mutex_lock(&g_lock);
    if (level >= g_level) {
        if (g_fp) {
            rotate_locked();
            fprintf(g_fp, "[%s] [%s] %s\n", stamp, level_name(level), msg);
            fflush(g_fp);
        } else {
            fprintf(stderr, "[%s] [%s] %s\n", stamp, level_name(level), msg);
        }
    }
    pthread_mutex_unlock(&g_lock);
}
