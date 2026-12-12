#pragma once

#include <stddef.h>
#include <time.h>

typedef struct {
    int connected;
    char state[32];        /* IDLE / RUNNING / PAUSE ... */
    char state_cn[32];     /* 空闲 / 打印中 ... */
    int progress;          /* 0..100 */
    int remaining_min;     /* 剩余分钟，-1 表示未知 */
    float nozzle_c;
    float bed_c;
    float chamber_c;
    char message[160];     /* 人类可读状态/错误 */
    char printer_name[64];
    char serial[32];
    char ip[48];
    int error;
    time_t updated;
} bambu_status_t;

void bambu_status_init(void);
void bambu_status_get(bambu_status_t *out);
void bambu_status_set_connection(int connected, const char *message);
void bambu_status_set_printer(const char *name, const char *serial, const char *ip);
void bambu_status_update(const char *state, int progress, int remaining_min,
                         float nozzle_c, float bed_c, float chamber_c,
                         const char *message);
void bambu_status_set_error(int error, const char *message);
void bambu_status_set_message(const char *message);
const char *bambu_state_cn(const char *state);

/* 写 /assets/bambulab_status.txt，方便 MTP 侧直接看；返回 0 成功。 */
int bambu_status_write_file(const char *path);
