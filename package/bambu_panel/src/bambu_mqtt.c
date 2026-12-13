#include "bambu_mqtt.h"
#include "log.h"
#include "status.h"

#include <cjson/cJSON.h>
#include <mosquitto.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define BAMBU_CA_PATH "/usr/share/bambu_panel/ca.pem"
#define BAMBU_MQTT_PORT 8883

static pthread_t g_thread;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static struct mosquitto *g_mosq;
static volatile int g_stop;
static volatile int g_connected;
static volatile int g_started;
static char g_ip[48];
static char g_serial[32];
static char g_access_code[64];
static char g_model[32];
static char g_cloud_user[128];
static char g_cloud_token[4096];
static char g_cloud_serial[41];
static int g_tls_verify;
static volatile int g_link;
static volatile int g_connect_cloud;
static uint32_t g_seq;
static unsigned long g_attempts;
static unsigned long g_failures;
static unsigned long g_disconnects;

static void on_connect(struct mosquitto *mosq, void *obj, int rc)
{
    (void)obj;
    if (rc != 0) {
        pthread_mutex_lock(&g_lock);
        g_failures++;
        pthread_mutex_unlock(&g_lock);
        BAMBU_LOGE("MQTT 连接被拒绝：%s", mosquitto_strerror(rc));
        bambu_status_set_connection(0, g_connect_cloud ?
            "云端 MQTT 鉴权失败，请重新登录" :
            "MQTT 鉴权失败，请检查 access_code");
        return;
    }

    pthread_mutex_lock(&g_lock);
    g_connected = 1;
    g_link = g_connect_cloud ? BAMBU_LINK_CLOUD : BAMBU_LINK_LAN;
    pthread_mutex_unlock(&g_lock);

    if (g_connect_cloud) {
        bambu_status_set_connection(1, "云端已连接，等待状态上报");
        BAMBU_LOGI("云端 MQTT 已连接 cn.mqtt.bambulab.com:8883，订阅 device/%s/report", g_cloud_serial);
    } else {
        bambu_status_set_connection(1, "已连接打印机，等待状态上报");
        BAMBU_LOGI("LAN MQTT 已连接 %s:%d，订阅 device/%s/report",
                   g_ip, BAMBU_MQTT_PORT, g_serial);
    }

    char topic[128];
    snprintf(topic, sizeof(topic), "device/%s/report",
             g_connect_cloud ? g_cloud_serial : g_serial);
    mosquitto_subscribe(mosq, NULL, topic, 0);

    snprintf(topic, sizeof(topic), "device/%s/request",
             g_connect_cloud ? g_cloud_serial : g_serial);
    const char *pushall =
        "{\"pushing\":{\"sequence_id\":\"0\",\"command\":\"pushall\","
        "\"version\":1,\"push_target\":1}}";
    mosquitto_publish(mosq, NULL, topic, (int)strlen(pushall), pushall, 0, 0);
}

static void on_disconnect(struct mosquitto *mosq, void *obj, int rc)
{
    (void)mosq;
    (void)obj;
    pthread_mutex_lock(&g_lock);
    g_connected = 0;
    g_link = BAMBU_LINK_OFFLINE;
    g_disconnects++;
    pthread_mutex_unlock(&g_lock);
    if (!g_stop)
        BAMBU_LOGW("MQTT 连接断开（rc=%d）", rc);
    bambu_status_set_connection(0, "连接断开，正在重连");
}

static double num_or(const cJSON *obj, const char *key, double dflt)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return cJSON_IsNumber(item) ? item->valuedouble : dflt;
}

static const char *str_or(const cJSON *obj, const char *key, const char *dflt)
{
    const cJSON *item = cJSON_GetObjectItemCaseSensitive(obj, key);
    return (cJSON_IsString(item) && item->valuestring) ? item->valuestring : dflt;
}

static void on_message(struct mosquitto *mosq, void *obj,
                       const struct mosquitto_message *msg)
{
    (void)mosq;
    (void)obj;
    if (!msg || !msg->payload || msg->payloadlen <= 0) return;

    char *json = malloc((size_t)msg->payloadlen + 1);
    if (!json) return;
    memcpy(json, msg->payload, (size_t)msg->payloadlen);
    json[msg->payloadlen] = 0;
    cJSON *root = cJSON_Parse(json);
    free(json);
    if (!root) {
        BAMBU_LOGW("收到无法解析的 MQTT 消息（%d 字节）", msg->payloadlen);
        return;
    }

    const cJSON *print = cJSON_GetObjectItemCaseSensitive(root, "print");
    if (!cJSON_IsObject(print))
        print = root;

    const char *state = str_or(print, "gcode_state", NULL);
    if (!state) {
        cJSON_Delete(root);
        return;
    }

    int progress = (int)num_or(print, "mc_percent", -1);
    int remaining = (int)num_or(print, "mc_remaining_time", -1);
    double nozzle = num_or(print, "nozzle_temper", 0);
    double bed = num_or(print, "bed_temper", 0);
    double chamber = num_or(print, "chamber_temper", 0);
    int print_error = (int)num_or(print, "print_error", 0);
    const char *job = str_or(print, "subtask_name", NULL);
    const char *message = job && *job ? job : "已连接";

    static char last_state[32];
    if (strcmp(last_state, state) != 0) {
        BAMBU_LOGI("打印机状态变化：%s -> %s（%s）", bambu_state_cn(last_state),
                   bambu_state_cn(state), state);
        snprintf(last_state, sizeof(last_state), "%s", state);
    }

    if (print_error) {
        bambu_status_set_error(print_error, "打印机报告错误");
        BAMBU_LOGE("打印机报告错误码 %d", print_error);
    } else {
        bambu_status_update(state, progress, remaining,
                            (float)nozzle, (float)bed, (float)chamber, message);
    }

    cJSON_Delete(root);
}

static int run_mode(int cloud)
{
    char client_id[64];
    snprintf(client_id, sizeof(client_id), "bambu-panel-%d-%s", getpid(), cloud ? "cloud" : "lan");

    struct mosquitto *mosq = mosquitto_new(client_id, true, NULL);
    if (!mosq) {
        BAMBU_LOGE("创建 MQTT 客户端失败");
        return -1;
    }

    g_connect_cloud = cloud;
    mosquitto_connect_callback_set(mosq, on_connect);
    mosquitto_disconnect_callback_set(mosq, on_disconnect);
    mosquitto_message_callback_set(mosq, on_message);

    if (cloud) {
        mosquitto_username_pw_set(mosq, g_cloud_user, g_cloud_token);
        /* 云端 broker 使用公网证书；设备无 CA bundle 时先不校验证书链。 */
        if (mosquitto_tls_set(mosq, BAMBU_CA_PATH, NULL, NULL, NULL, NULL) != MOSQ_ERR_SUCCESS)
            BAMBU_LOGW("云端 TLS 初始化失败（用本地 CA 占位）");
        mosquitto_tls_opts_set(mosq, 0, NULL, NULL);
        mosquitto_tls_insecure_set(mosq, true);
    } else {
        mosquitto_username_pw_set(mosq, "bblp", g_access_code);
        if (mosquitto_tls_set(mosq, BAMBU_CA_PATH, NULL, NULL, NULL, NULL) != MOSQ_ERR_SUCCESS)
            BAMBU_LOGW("加载打印机 CA 失败，将使用不校验证书模式");
        if (!g_tls_verify)
            mosquitto_tls_opts_set(mosq, 0, NULL, NULL);
        mosquitto_tls_insecure_set(mosq, g_tls_verify ? false : true);
    }

    pthread_mutex_lock(&g_lock);
    g_mosq = mosq;
    pthread_mutex_unlock(&g_lock);

    const char *host = cloud ? "cn.mqtt.bambulab.com" : g_ip;
    BAMBU_LOGI("正在连接 %s MQTT：%s:8883", cloud ? "云端" : "LAN", host);
    pthread_mutex_lock(&g_lock);
    g_attempts++;
    pthread_mutex_unlock(&g_lock);
    int rc = mosquitto_connect(mosq, host, BAMBU_MQTT_PORT, 15);
    if (rc != MOSQ_ERR_SUCCESS) {
        BAMBU_LOGW("%s MQTT 连接失败：%s", cloud ? "云端" : "LAN", mosquitto_strerror(rc));
        mosquitto_destroy(mosq);
        pthread_mutex_lock(&g_lock);
        g_mosq = NULL;
        pthread_mutex_unlock(&g_lock);
        return -1;
    }

    (void)mosquitto_loop_forever(mosq, 1000, 1);
    mosquitto_destroy(mosq);
    pthread_mutex_lock(&g_lock);
    g_mosq = NULL;
    pthread_mutex_unlock(&g_lock);
    return 0;
}

static void *mqtt_thread(void *arg)
{
    (void)arg;
    mosquitto_lib_init();

    const int have_lan = g_ip[0] && g_access_code[0];
    const int have_cloud = g_cloud_token[0] && g_cloud_user[0] && g_cloud_serial[0];
    int lan_fail = 0;
    int cloud_mode = !have_lan && have_cloud;

    while (!g_stop) {
        if (!cloud_mode) {
            int rc = run_mode(0);
            if (rc < 0) {
                lan_fail++;
                g_link = BAMBU_LINK_LAN_FAIL;
                if (have_cloud && lan_fail >= 3) {
                    BAMBU_LOGW("局域网连续失败，切换到云端 MQTT");
                    bambu_status_set_connection(0, "局域网连接失败，切换到云端");
                    cloud_mode = 1;
                    continue;
                }
                bambu_status_set_connection(0, have_cloud ?
                    "局域网连接失败，准备切云端" : "局域网连接失败");
            } else {
                lan_fail = 0;
            }
            if (!g_stop) sleep(5);
        } else {
            if (!have_cloud) {
                sleep(5);
                continue;
            }
            g_link = BAMBU_LINK_CLOUD;
            int rc = run_mode(1);
            if (rc < 0) {
                g_link = BAMBU_LINK_OFFLINE;
                bambu_status_set_connection(0, "云端连接失败，重试中");
                sleep(5);
            } else if (!g_stop) {
                sleep(2);
            }
            if (have_lan) {
                cloud_mode = 0;
                lan_fail = 0;
            }
        }
    }

    mosquitto_lib_cleanup();
    return NULL;
}

static uint32_t next_seq(void)
{
    uint32_t v;
    pthread_mutex_lock(&g_lock);
    v = ++g_seq;
    pthread_mutex_unlock(&g_lock);
    return v;
}

static int publish_root(cJSON *root, const char *what)
{
    if (!root) return -1;
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return -1;

    char topic[128];
    int rc = -1;
    pthread_mutex_lock(&g_lock);
    if (g_mosq && g_connected) {
        snprintf(topic, sizeof(topic), "device/%s/request", g_serial);
        rc = mosquitto_publish(g_mosq, NULL, topic, (int)strlen(json), json, 0, 0);
    }
    pthread_mutex_unlock(&g_lock);

    if (rc == MOSQ_ERR_SUCCESS) {
        BAMBU_LOGI("已发送 LAN 命令：%s", what);
    } else {
        BAMBU_LOGW("发送 LAN 命令失败（%s）：未连接打印机", what);
    }
    cJSON_free(json);
    return rc == MOSQ_ERR_SUCCESS ? 0 : -1;
}

int bambu_mqtt_print_cmd(const char *command, const char *param)
{
    if (!command) return -1;
    cJSON *print = cJSON_CreateObject();
    if (!print) return -1;
    cJSON_AddStringToObject(print, "command", command);
    if (param)
        cJSON_AddStringToObject(print, "param", param);
    else if (!strcmp(command, "pause") || !strcmp(command, "resume") ||
             !strcmp(command, "stop"))
        cJSON_AddStringToObject(print, "param", "");

    char seq[16];
    snprintf(seq, sizeof(seq), "%u", next_seq());
    cJSON_AddStringToObject(print, "sequence_id", seq);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        cJSON_Delete(print);
        return -1;
    }
    cJSON_AddItemToObject(root, "print", print);
    return publish_root(root, command);
}

int bambu_mqtt_set_speed(int level)
{
    if (level < 1 || level > 4) return -1;
    char param[4];
    snprintf(param, sizeof(param), "%d", level);
    return bambu_mqtt_print_cmd("print_speed", param);
}

int bambu_mqtt_set_light(int on)
{
    cJSON *sys = cJSON_CreateObject();
    if (!sys) return -1;
    cJSON_AddStringToObject(sys, "command", "ledctrl");
    cJSON_AddStringToObject(sys, "led_node", "chamber_light");
    cJSON_AddStringToObject(sys, "led_mode", on ? "on" : "off");
    cJSON_AddNumberToObject(sys, "led_on_time", 0);
    cJSON_AddNumberToObject(sys, "led_off_time", 0);
    cJSON_AddNumberToObject(sys, "loop_times", 0);
    cJSON_AddNumberToObject(sys, "interval_time", 0);
    char seq[16];
    snprintf(seq, sizeof(seq), "%u", next_seq());
    cJSON_AddStringToObject(sys, "sequence_id", seq);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        cJSON_Delete(sys);
        return -1;
    }
    cJSON_AddItemToObject(root, "system", sys);
    return publish_root(root, on ? "灯光开" : "灯光关");
}

static int is_p1_family(void)
{
    return !strcasecmp(g_model, "P1P") || !strcasecmp(g_model, "P1S") ||
           !strcasecmp(g_model, "A1") || !strcasecmp(g_model, "A1MINI");
}

static int set_temp(const char *json_cmd, const char *json_field,
                    const char *gcode, int celsius)
{
    if (is_p1_family()) {
        char line[48];
        snprintf(line, sizeof(line), gcode, celsius);
        return bambu_mqtt_print_cmd("gcode_line", line);
    }

    cJSON *print = cJSON_CreateObject();
    if (!print) return -1;
    cJSON_AddStringToObject(print, "command", json_cmd);
    if (!strcmp(json_cmd, "set_nozzle_temp"))
        cJSON_AddNumberToObject(print, "extruder_index", 0);
    cJSON_AddNumberToObject(print, json_field, celsius);
    char seq[16];
    snprintf(seq, sizeof(seq), "%u", next_seq());
    cJSON_AddStringToObject(print, "sequence_id", seq);

    cJSON *root = cJSON_CreateObject();
    if (!root) {
        cJSON_Delete(print);
        return -1;
    }
    cJSON_AddItemToObject(root, "print", print);
    return publish_root(root, json_cmd);
}

int bambu_mqtt_set_nozzle(int celsius)
{
    if (celsius < 0 || celsius > 320) return -1;
    return set_temp("set_nozzle_temp", "target_temp", "M104 S%d\n", celsius);
}

int bambu_mqtt_set_bed(int celsius)
{
    if (celsius < 0 || celsius > 120) return -1;
    return set_temp("set_bed_temp", "temp", "M140 S%d\n", celsius);
}

int bambu_mqtt_start(const bambu_config_t *cfg)
{
    if (!cfg) return -1;
    snprintf(g_ip, sizeof(g_ip), "%s", cfg->printer_ip);
    snprintf(g_serial, sizeof(g_serial), "%s", cfg->printer_serial);
    snprintf(g_access_code, sizeof(g_access_code), "%s", cfg->access_code);
    snprintf(g_model, sizeof(g_model), "%s", cfg->printer_model);
    snprintf(g_cloud_user, sizeof(g_cloud_user), "%s", cfg->cloud_account);
    snprintf(g_cloud_token, sizeof(g_cloud_token), "%s", cfg->cloud_token);
    snprintf(g_cloud_serial, sizeof(g_cloud_serial), "%s",
             cfg->cloud_serial[0] ? cfg->cloud_serial : cfg->printer_serial);
    g_tls_verify = cfg->tls_verify;
    g_stop = 0;
    g_connected = 0;
    g_started = 0;

    if (pthread_create(&g_thread, NULL, mqtt_thread, NULL) != 0) {
        BAMBU_LOGE("创建 MQTT 线程失败");
        return -1;
    }
    g_started = 1;
    return 0;
}

void bambu_mqtt_stop(void)
{
    if (!g_started) return;
    g_stop = 1;
    pthread_mutex_lock(&g_lock);
    struct mosquitto *mosq = g_mosq;
    if (mosq) mosquitto_disconnect(mosq);
    pthread_mutex_unlock(&g_lock);
    /* 唤醒阻塞在 loop_forever() 的 MQTT 线程，避免关机时永久 join */
    if (mosq) mosquitto_loop_stop(mosq, true);
    pthread_join(g_thread, NULL);
    g_connected = 0;
    g_started = 0;
}

int bambu_mqtt_connected(void)
{
    return g_connected;
}

bambu_link_kind_t bambu_mqtt_link_kind(void)
{
    return (bambu_link_kind_t)g_link;
}

void bambu_mqtt_get_stats(bambu_mqtt_stats_t *out)
{
    if (!out) return;
    pthread_mutex_lock(&g_lock);
    out->attempts = g_attempts;
    out->failures = g_failures;
    out->disconnects = g_disconnects;
    pthread_mutex_unlock(&g_lock);
}

const char *bambu_mqtt_link_text(void)
{
    switch (g_link) {
    case BAMBU_LINK_LAN: return "LAN";
    case BAMBU_LINK_CLOUD: return "云端";
    case BAMBU_LINK_LAN_FAIL: return g_cloud_token[0] ? "LAN失败→云端" : "LAN失败";
    default: return "离线";
    }
}
