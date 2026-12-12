#pragma once

#include <stddef.h>

typedef enum {
    BAMBU_LOG_DEBUG = 0,
    BAMBU_LOG_INFO = 1,
    BAMBU_LOG_WARN = 2,
    BAMBU_LOG_ERROR = 3,
} bambu_log_level_t;

int bambu_log_init(const char *path, const char *level);
void bambu_log_close(void);
void bambu_log_set_level(const char *level);
bambu_log_level_t bambu_log_level_from_string(const char *level);
const char *bambu_log_level_name(bambu_log_level_t level);

void bambu_log(bambu_log_level_t level, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

#define BAMBU_LOGD(...) bambu_log(BAMBU_LOG_DEBUG, __VA_ARGS__)
#define BAMBU_LOGI(...) bambu_log(BAMBU_LOG_INFO,  __VA_ARGS__)
#define BAMBU_LOGW(...) bambu_log(BAMBU_LOG_WARN,  __VA_ARGS__)
#define BAMBU_LOGE(...) bambu_log(BAMBU_LOG_ERROR, __VA_ARGS__)
