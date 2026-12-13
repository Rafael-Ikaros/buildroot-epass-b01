#include "bambu_mqtt.h"
#include "camera.h"
#include "config.h"
#include "drm_ui.h"
#include "log.h"
#include "status.h"
#include "wifi.h"

#include <arpa/inet.h>
#include <fcntl.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <pthread.h>
#include <sys/file.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define CONFIG_PATH "/assets/bambulab.txt"
#define CONFIG_EXAMPLE "/assets/bambulab.txt.example"
#define LOG_PATH "/assets/bambulab.log"
#define STATUS_PATH "/assets/bambulab_status.txt"
#define HEALTH_PATH "/assets/bambu_health.txt"

static volatile int g_running = 1;
static int g_lock_fd = -1;
static pthread_t g_mock_thread;
static volatile int g_mock_stop;

static void on_shutdown_timeout(int sig)
{
    (void)sig;
    _exit(0);
}

static int acquire_single_instance(void)
{
    /* O_CLOEXEC 必须加：system()/popen() 的子进程绝不能继承这把 flock，
       否则 wpa_supplicant 等后台进程会在 App 退出后继续占锁，导致新实例永远
       以 75 退出、S45app 无限重启、屏幕黑屏。 */
    g_lock_fd = open("/tmp/bambu_panel.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (g_lock_fd < 0) return 0;
    fcntl(g_lock_fd, F_SETFD, FD_CLOEXEC);
    if (flock(g_lock_fd, LOCK_EX | LOCK_NB) != 0) {
        close(g_lock_fd);
        g_lock_fd = -1;
        return -1;
    }
    ftruncate(g_lock_fd, 0);
    dprintf(g_lock_fd, "%d\n", getpid());
    return 0;
}

static void release_single_instance(void)
{
    if (g_lock_fd >= 0) {
        close(g_lock_fd);
        g_lock_fd = -1;
        unlink("/tmp/bambu_panel.lock");
    }
}

static void on_signal(int sig)
{
    (void)sig;
    g_running = 0;
}

static void *mock_thread(void *arg)
{
    (void)arg;
    BAMBU_LOGI("Mock 模式已启动：不使用真实打印机，仅用于界面/配置验证");
    bambu_status_set_printer("Mock P1S", "MOCK0001", "192.168.1.50");
    bambu_status_set_connection(1, "Mock 数据");

    int progress = 0;
    while (!g_mock_stop) {
        progress += 5;
        if (progress > 100) progress = 0;
        bambu_status_update("RUNNING", progress, (100 - progress) / 2,
                            220.0f, 60.0f, 35.0f, "Mock 打印任务");
        sleep(2);
    }
    return NULL;
}

static void get_wlan_ip(char *out, size_t len)
{
    int fd = socket(AF_INET, SOCK_DGRAM, 0);
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    snprintf(ifr.ifr_name, sizeof(ifr.ifr_name), "wlan0");
    if (fd >= 0 && ioctl(fd, SIOCGIFADDR, &ifr) == 0) {
        struct sockaddr_in *sin = (struct sockaddr_in *)&ifr.ifr_addr;
        snprintf(out, len, "%s", inet_ntoa(sin->sin_addr));
    } else {
        snprintf(out, len, "none");
    }
    if (fd >= 0) close(fd);
}

static long read_rss_kb(void)
{
    FILE *f = fopen("/proc/self/statm", "r");
    long total = 0, rss = 0;
    if (f) {
        if (fscanf(f, "%ld %ld", &total, &rss) != 2) rss = 0;
        fclose(f);
    }
    return rss * (sysconf(_SC_PAGESIZE) / 1024);
}

static long read_uptime_s(void)
{
    FILE *f = fopen("/proc/uptime", "r");
    double up = 0;
    if (f) {
        if (fscanf(f, "%lf", &up) != 1) up = 0;
        fclose(f);
    }
    return (long)up;
}

static void write_health(const bambu_config_t *cfg)
{
    bambu_status_t st;
    bambu_status_get(&st);
    bambu_camera_stats_t cam;
    bambu_camera_get_stats(&cam);
    bambu_mqtt_stats_t mst;
    bambu_mqtt_get_stats(&mst);
    char ip[32];
    get_wlan_ip(ip, sizeof(ip));
    int rssi = bambu_wifi_rssi();
    char tmp[128];
    snprintf(tmp, sizeof(tmp), "%s.tmp", HEALTH_PATH);
    FILE *f = fopen(tmp, "w");
    if (!f) return;
    fprintf(f, "time=%ld\n", (long)time(NULL));
    fprintf(f, "uptime_s=%ld\n", read_uptime_s());
    fprintf(f, "rss_kb=%ld\n", read_rss_kb());
    fprintf(f, "mode=%s\n", bambu_mode_name(cfg->mode));
    fprintf(f, "rotation=%d\n", cfg->rotation);
    fprintf(f, "window_corner=%s\n", cfg->window_corner);
    fprintf(f, "wifi_ip=%s\n", ip);
    fprintf(f, "wifi_rssi_dbm=%d\n", rssi);
    fprintf(f, "mqtt_link=%s\n", bambu_mqtt_link_text());
    fprintf(f, "mqtt_attempts=%lu\n", mst.attempts);
    fprintf(f, "mqtt_failures=%lu\n", mst.failures);
    fprintf(f, "mqtt_disconnects=%lu\n", mst.disconnects);
    fprintf(f, "camera=%s\n", bambu_camera_state_text());
    fprintf(f, "cam_frames=%lu\n", cam.frames);
    fprintf(f, "cam_decode_errors=%lu\n", cam.decode_errors);
    fprintf(f, "cam_connect_errors=%lu\n", cam.connect_errors);
    fprintf(f, "cam_connects=%lu\n", cam.connects);
    fprintf(f, "cam_reconnects=%lu\n", cam.reconnects);
    fprintf(f, "cam_last_frame_age_s=%ld\n", cam.last_frame_age_s);
    fprintf(f, "printer=%s\n", st.printer_name);
    fprintf(f, "serial=%s\n", st.serial);
    fprintf(f, "state=%s\n", st.state_cn);
    fprintf(f, "progress=%d\n", st.progress);
    fprintf(f, "remaining_min=%d\n", st.remaining_min);
    fprintf(f, "nozzle=%.1f\n", st.nozzle_c);
    fprintf(f, "bed=%.1f\n", st.bed_c);
    fprintf(f, "chamber=%.1f\n", st.chamber_c);
    fprintf(f, "message=%s\n", st.message);
    fclose(f);
    rename(tmp, HEALTH_PATH);
}

static void ensure_config_template(void)
{
    if (access(CONFIG_PATH, F_OK) == 0)
        return;

    if (access(CONFIG_EXAMPLE, F_OK) == 0) {
        char cmd[256];
        snprintf(cmd, sizeof(cmd), "cp %s %s", CONFIG_EXAMPLE, CONFIG_PATH);
        if (system(cmd) == 0) {
            BAMBU_LOGI("未找到配置，已生成模板 %s，请通过 MTP 修改后重启",
                       CONFIG_PATH);
            return;
        }
    }
    BAMBU_LOGW("未找到 %s，也没有模板可复制", CONFIG_PATH);
}

int main(int argc, char **argv)
{
    (void)argc;
    (void)argv;

    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);

    bambu_status_init();
    bambu_config_t cfg;
    bambu_config_defaults(&cfg);

    char err[256] = "";
    int loaded = bambu_config_load(CONFIG_PATH, &cfg, err, sizeof(err));
    bambu_log_init(LOG_PATH, cfg.log_level);
    BAMBU_LOGI("Bambu 面板启动（版本 0.1，模式 %s）", bambu_mode_name(cfg.mode));

    if (acquire_single_instance() != 0) {
        BAMBU_LOGW("已有 bambu_panel 实例在运行，本实例退出，避免抢 DRM");
        return 75;
    }

    if (loaded != 0) {
        BAMBU_LOGE("%s", err);
        ensure_config_template();
        bambu_status_set_error(1, "缺少配置文件，请通过 MTP 放入 bambulab.txt");
    } else if (bambu_config_validate(&cfg, err, sizeof(err)) != 0) {
        BAMBU_LOGE("配置不完整：%s", err);
        bambu_status_set_error(1, err);
    } else {
        BAMBU_LOGI("配置读取成功：模式=%s，打印机=%s，序列号=%s",
                   bambu_mode_name(cfg.mode),
                   cfg.printer_ip[0] ? cfg.printer_ip : "(无)",
                   cfg.printer_serial[0] ? cfg.printer_serial : "(无)");
        bambu_status_set_printer(cfg.printer_name, cfg.printer_serial,
                                 cfg.printer_ip);

        if (bambu_wifi_apply(&cfg) != 0)
            BAMBU_LOGW("Wi-Fi 未就绪，Bambu 连接可能失败；日志会继续写入");

        if (cfg.mode == BAMBU_MODE_MOCK) {
            pthread_create(&g_mock_thread, NULL, mock_thread, NULL);
        } else if (cfg.mode == BAMBU_MODE_LAN) {
            bambu_mqtt_start(&cfg);
            if (cfg.camera)
                bambu_camera_start(&cfg);
        } else if (cfg.mode == BAMBU_MODE_CLOUD) {
            bambu_mqtt_start(&cfg);
            BAMBU_LOGI("云端模式：状态走云端 MQTT；本地摄像头不启动");
        }
    }

    bambu_ui_set_keys_enabled(cfg.keys_enable);
    bambu_ui_set_rotation(cfg.rotation);
    bambu_ui_set_window_corner(cfg.window_corner);
    bambu_ui_set_camera_expected(cfg.camera);
    if (bambu_ui_init() != 0)
        BAMBU_LOGW("状态屏初始化失败，将以无界面方式继续运行（日志/状态文件仍可用）");

    time_t last_status = 0;
    time_t last_health_log = 0;
    while (g_running) {
        if (bambu_ui_ready())
            bambu_ui_poll();
        else
            usleep(100 * 1000);

        time_t now = time(NULL);
        if (now != last_status) {
            last_status = now;
            if (bambu_status_write_file(STATUS_PATH) != 0)
                BAMBU_LOGW("写入状态文件 %s 失败", STATUS_PATH);
            write_health(&cfg);
        }

        if (last_health_log == 0 || now - last_health_log >= 60) {
            last_health_log = now;
            bambu_camera_stats_t cam;
            bambu_camera_get_stats(&cam);
            char ip[32];
            get_wlan_ip(ip, sizeof(ip));
            int rssi = bambu_wifi_rssi();
            bambu_mqtt_stats_t mst;
            bambu_mqtt_get_stats(&mst);
            BAMBU_LOGI("[HEALTH] up=%lds rss=%ldKB wifi=%s rssi=%ddBm link=%s mqtt=%lu/%lu/%lu cam=%s "
                       "frames=%lu decode_err=%lu conn_err=%lu connects=%lu reconnects=%lu last_frame=%lds",
                       read_uptime_s(), read_rss_kb(), ip, rssi, bambu_mqtt_link_text(),
                       mst.attempts, mst.failures, mst.disconnects,
                       bambu_camera_state_text(), cam.frames, cam.decode_errors,
                       cam.connect_errors, cam.connects, cam.reconnects,
                       cam.last_frame_age_s);
        }
    }

    BAMBU_LOGI("收到退出信号，正在停止…");
    /* 任一 stop 路径卡住时，最多 12 秒后强制退出；S45app 会再拉起 */
    signal(SIGALRM, on_shutdown_timeout);
    alarm(12);
    g_mock_stop = 1;
    if (g_mock_thread) pthread_join(g_mock_thread, NULL);
    BAMBU_LOGI("停止 MQTT…");
    bambu_mqtt_stop();
    BAMBU_LOGI("MQTT 已停止");
    BAMBU_LOGI("停止摄像头…");
    bambu_camera_stop();
    BAMBU_LOGI("摄像头已停止");
    bambu_ui_deinit();
    bambu_status_write_file(STATUS_PATH);
    alarm(0);
    BAMBU_LOGI("Bambu 面板已退出");
    bambu_log_close();
    release_single_instance();
    return 0;
}
