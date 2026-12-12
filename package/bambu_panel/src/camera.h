#pragma once

#include "config.h"

#include <stdint.h>

int bambu_camera_start(const bambu_config_t *cfg);
void bambu_camera_stop(void);

/* 取最新预览帧（RGB565，内部双缓冲，指针在下一次换帧前有效） */
int bambu_camera_get_preview(uint16_t **pixels, int *width, int *height,
                             uint32_t *seq);
const char *bambu_camera_state_text(void);

typedef struct {
    unsigned long frames;
    unsigned long decode_errors;
    unsigned long connect_errors;
    unsigned long connects;
    unsigned long reconnects;
    long last_frame_age_s;
} bambu_camera_stats_t;

void bambu_camera_get_stats(bambu_camera_stats_t *out);
