#pragma once

#include "config.h"

int bambu_mqtt_start(const bambu_config_t *cfg);
void bambu_mqtt_stop(void);
typedef enum {
    BAMBU_LINK_OFFLINE = 0,
    BAMBU_LINK_LAN,
    BAMBU_LINK_CLOUD,
    BAMBU_LINK_LAN_FAIL,
} bambu_link_kind_t;

int bambu_mqtt_connected(void);
bambu_link_kind_t bambu_mqtt_link_kind(void);
const char *bambu_mqtt_link_text(void);

typedef struct {
    unsigned long attempts;
    unsigned long failures;
    unsigned long disconnects;
} bambu_mqtt_stats_t;
void bambu_mqtt_get_stats(bambu_mqtt_stats_t *out);

/* LAN 控制：返回 0 表示已交给 MQTT，-1 表示未连接/参数错误 */
int bambu_mqtt_print_cmd(const char *command, const char *param);
int bambu_mqtt_set_speed(int level_1_to_4);
int bambu_mqtt_set_light(int on);
int bambu_mqtt_set_nozzle(int celsius);
int bambu_mqtt_set_bed(int celsius);
