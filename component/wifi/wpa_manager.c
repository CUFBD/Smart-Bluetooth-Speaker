#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "base_utils.h"
#include "common/wpa_ctrl.h"
#include "osal_thread.h"
#include "wpa_manager.h"

static osal_thread_t event_thread = NULL;
static struct wpa_ctrl *g_pstWpaCtrl = NULL;
static pthread_mutex_t g_wpa_ctrl_mutex = PTHREAD_MUTEX_INITIALIZER;
static WPA_WIFI_STATUS_E g_wifi_status = WPA_WIFI_CLOSE;
static WPA_WIFI_CONNECT_STATUS_E g_connect_status = WPA_WIFI_INACTIVE;
connect_status_callback_fun connect_status_func = NULL;
wifi_status_callback_fun wifi_status_func = NULL;

static time_t g_last_dhcp_time = 0;

static int wlan0_has_ipv4(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (fd < 0)
        return 0;
    struct ifreq ifr;
    memset(&ifr, 0, sizeof(ifr));
    strncpy(ifr.ifr_name, STA_IFNAME, IFNAMSIZ - 1);
    int ok = 0;
    if (ioctl(fd, SIOCGIFADDR, &ifr) == 0) {
        uint32_t ip = ntohl(((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr.s_addr);
        ok = (ip != 0 && ip != 0x7f000001u);
    }
    close(fd);
    return ok;
}

static void ensure_dhcp_if_needed(void)
{
    if (wlan0_has_ipv4())
        return;
    time_t now = time(NULL);
    if (now - g_last_dhcp_time < 8)
        return;
    g_last_dhcp_time = now;
    printf("[WiFi] L2 已关联热点但尚无 IPv4，触发 udhcpc 获取 IP...\n");
    char cmd[96];
    snprintf(cmd, sizeof(cmd), "udhcpc -i %s -t 5 -T 2 -A 5 -q -b >/dev/null 2>&1", STA_IFNAME);
    (void)system(cmd);
}

static void wpa_manager_prepare_config(void)
{
    mkdir("/etc/wifi", 0755);
    mkdir("/etc/wifi/wpa_supplicant", 0755);
    mkdir(WPA_CTRL_DIR, 0755);

    FILE *fp = fopen(STA_CONFIG_PATH, "r");
    if (fp != NULL) {
        fclose(fp);
        return;
    }

    fp = fopen(STA_CONFIG_PATH, "w");
    if (fp == NULL) {
        perror("open default WiFi config");
        return;
    }

    fprintf(fp,
            "ctrl_interface=%s\n"
            "update_config=1\n"
            "country=CN\n\n",
            WPA_CTRL_DIR);
    fclose(fp);
    chmod(STA_CONFIG_PATH, 0600);
}

static int wifi_send_command(const char *cmd, char *reply, size_t *reply_len)
{
    int ret;
    if (!cmd || !reply || !reply_len)
        return -1;

    pthread_mutex_lock(&g_wpa_ctrl_mutex);
    if (g_pstWpaCtrl == NULL) {
        pthread_mutex_unlock(&g_wpa_ctrl_mutex);
        return -1;
    }
    ret = wpa_ctrl_request(g_pstWpaCtrl, cmd, strlen(cmd), reply, reply_len, NULL);
    pthread_mutex_unlock(&g_wpa_ctrl_mutex);
    return (ret < 0) ? ret : 0;
}

static void wpa_manager_wifi_on(void)
{
    char cmdstr[200];
    char ctrl_path1[128];
    char ctrl_path2[128];
    wpa_manager_prepare_config();
    snprintf(ctrl_path1, sizeof(ctrl_path1), "%s/%s", WPA_CTRL_DIR, STA_IFNAME);
    snprintf(ctrl_path2, sizeof(ctrl_path2), "/var/run/wpa_supplicant/%s", STA_IFNAME);

    /* 若系统已有 wpa_supplicant 且任一控制 socket 存在，直接复用，不要杀掉已连上热点的进程！ */
    if (base_utils_get_process_state("wpa_supplicant", 14) == 1 &&
        (access(ctrl_path1, F_OK) == 0 || access(ctrl_path2, F_OK) == 0)) {
        ensure_dhcp_if_needed();
        return;
    }

    if (base_utils_get_process_state("wpa_supplicant", 14) == 1) {
        (void)system("killall wpa_supplicant 2>/dev/null");
        sleep(1);
    }

    snprintf(cmdstr, sizeof(cmdstr), "ifconfig %s up", STA_IFNAME);
    (void)system(cmdstr);
    snprintf(cmdstr, sizeof(cmdstr), "mkdir -p %s", WPA_CTRL_DIR);
    (void)system(cmdstr);
    snprintf(cmdstr, sizeof(cmdstr), "wpa_supplicant -i %s -c %s -C %s -B",
             STA_IFNAME, STA_CONFIG_PATH, WPA_CTRL_DIR);
    (void)system(cmdstr);
}

static int wpa_manager_wait_for_socket(unsigned int timeout_ms)
{
    unsigned int waited = 0;
    while (waited < timeout_ms) {
        pthread_mutex_lock(&g_wpa_ctrl_mutex);
        int ready = (g_pstWpaCtrl != NULL);
        pthread_mutex_unlock(&g_wpa_ctrl_mutex);
        if (ready)
            return 0;
        osal_thread_sleep(100);
        waited += 100;
    }
    return -1;
}

static int wpa_manager_connect_socket(void)
{
    char path1[128], path2[128];
    snprintf(path1, sizeof(path1), "%s/%s", WPA_CTRL_DIR, STA_IFNAME);
    snprintf(path2, sizeof(path2), "/var/run/wpa_supplicant/%s", STA_IFNAME);

    struct wpa_ctrl *ctrl = wpa_ctrl_open(path1);
    if (!ctrl)
        ctrl = wpa_ctrl_open(path2);
    if (!ctrl)
        return -1;

    int ret = wpa_ctrl_attach(ctrl);
    if (ret < 0) {
        wpa_ctrl_close(ctrl);
        return ret;
    }

    pthread_mutex_lock(&g_wpa_ctrl_mutex);
    if (g_pstWpaCtrl == NULL)
        g_pstWpaCtrl = ctrl;
    else
        wpa_ctrl_close(ctrl);
    pthread_mutex_unlock(&g_wpa_ctrl_mutex);
    g_wifi_status = WPA_WIFI_OPEN;
    if (wifi_status_func)
        wifi_status_func(g_wifi_status);
    return 0;
}

void wpa_manager_wifi_save_config(void)
{
    char reply_buf[256] = {0};
    size_t reply_len = sizeof(reply_buf) - 1;
    (void)wifi_send_command("SAVE_CONFIG", reply_buf, &reply_len);
}

/* 修复原 256B 缓冲区截断 STATUS 导致漏判 wpa_state=COMPLETED 及漏跑 udhcpc 的问题 */
void wpa_manager_wifi_status(void)
{
    char reply_buf[2048];
    memset(reply_buf, 0, sizeof(reply_buf));
    size_t reply_len = sizeof(reply_buf) - 1;

    if (wifi_send_command("STATUS", reply_buf, &reply_len) == 0) {
        if (reply_len >= sizeof(reply_buf))
            reply_len = sizeof(reply_buf) - 1;
        reply_buf[reply_len] = '\0';

        if (strstr(reply_buf, "wpa_state=COMPLETED") != NULL) {
            ensure_dhcp_if_needed();
            g_connect_status = wlan0_has_ipv4() ? WPA_WIFI_CONNECT : WPA_WIFI_SCANNING;
            /* 若刚触发 DHCP，最多快速等待 2s 让图标立刻变绿 */
            if (g_connect_status != WPA_WIFI_CONNECT) {
                for (int i = 0; i < 10; i++) {
                    usleep(200 * 1000);
                    if (wlan0_has_ipv4()) {
                        g_connect_status = WPA_WIFI_CONNECT;
                        break;
                    }
                }
            }
        } else if (strstr(reply_buf, "wpa_state=DISCONNECTED") != NULL) {
            g_connect_status = WPA_WIFI_DISCONNECT;
        } else if (strstr(reply_buf, "wpa_state=SCANNING") != NULL) {
            g_connect_status = WPA_WIFI_SCANNING;
        } else if (strstr(reply_buf, "wpa_state=INACTIVE") != NULL) {
            g_connect_status = WPA_WIFI_INACTIVE;
        }
    } else if (wlan0_has_ipv4()) {
        /* 兜底：若外部网络守护已使 wlan0 拿到有效 IP，UI 同样应显示已连接 */
        g_connect_status = WPA_WIFI_CONNECT;
    }

    if (connect_status_func != NULL)
        connect_status_func(g_connect_status);
}

int wpa_manager_wifi_connect(wpa_ctrl_wifi_info_t *wifi_info)
{
    char reply_buf[256] = {0};
    size_t reply_len = sizeof(reply_buf) - 1;
    int ret;
    int net_id = -1;

    if (!wifi_info || wifi_info->ssid[0] == '\0')
        return -1;

    if (wpa_manager_wait_for_socket(5000) != 0) {
        wpa_manager_wifi_on();
        if (wpa_manager_wait_for_socket(5000) != 0)
            return -1;
    }

    reply_len = sizeof(reply_buf) - 1;
    wifi_send_command("REMOVE_NETWORK all", reply_buf, &reply_len);
    reply_len = sizeof(reply_buf) - 1;
    wifi_send_command("SAVE_CONFIG", reply_buf, &reply_len);

    reply_len = sizeof(reply_buf) - 1;
    ret = wifi_send_command("ADD_NETWORK", reply_buf, &reply_len);
    if (ret != 0)
        return ret;
    if (reply_len >= sizeof(reply_buf))
        reply_len = sizeof(reply_buf) - 1;
    reply_buf[reply_len] = '\0';
    net_id = atoi(reply_buf);

    char cmd_buf[128];
    reply_len = sizeof(reply_buf) - 1;
    snprintf(cmd_buf, sizeof(cmd_buf), "SET_NETWORK %d ssid \"%s\"", net_id, wifi_info->ssid);
    if ((ret = wifi_send_command(cmd_buf, reply_buf, &reply_len)) != 0)
        return ret;

    reply_len = sizeof(reply_buf) - 1;
    snprintf(cmd_buf, sizeof(cmd_buf), "SET_NETWORK %d psk \"%s\"", net_id, wifi_info->psw);
    if ((ret = wifi_send_command(cmd_buf, reply_buf, &reply_len)) != 0)
        return ret;

    reply_len = sizeof(reply_buf) - 1;
    snprintf(cmd_buf, sizeof(cmd_buf), "ENABLE_NETWORK %d", net_id);
    if ((ret = wifi_send_command(cmd_buf, reply_buf, &reply_len)) != 0)
        return ret;

    reply_len = sizeof(reply_buf) - 1;
    snprintf(cmd_buf, sizeof(cmd_buf), "SELECT_NETWORK %d", net_id);
    return wifi_send_command(cmd_buf, reply_buf, &reply_len);
}

void *wpa_manager_event_thread(void *arg)
{
    (void)arg;
    pthread_setcancelstate(PTHREAD_CANCEL_ENABLE, NULL);
    pthread_setcanceltype(PTHREAD_CANCEL_DEFERRED, NULL);

    wpa_manager_wifi_on();
    int sync_ticks = 0;

    while (1) {
        pthread_mutex_lock(&g_wpa_ctrl_mutex);
        int ctrl_ready = (g_pstWpaCtrl != NULL);
        pthread_mutex_unlock(&g_wpa_ctrl_mutex);

        if (!ctrl_ready) {
            if (wpa_manager_connect_socket() == 0) {
                wpa_manager_wifi_status();
            } else {
                if (wlan0_has_ipv4() && connect_status_func)
                    connect_status_func(WPA_WIFI_CONNECT);
                osal_thread_sleep(1000);
                continue;
            }
        }

        pthread_mutex_lock(&g_wpa_ctrl_mutex);
        if (g_pstWpaCtrl) {
            int pending = wpa_ctrl_pending(g_pstWpaCtrl);
            if (pending < 0) {
                wpa_ctrl_detach(g_pstWpaCtrl);
                wpa_ctrl_close(g_pstWpaCtrl);
                g_pstWpaCtrl = NULL;
                pthread_mutex_unlock(&g_wpa_ctrl_mutex);
                g_connect_status = WPA_WIFI_DISCONNECT;
                continue;
            }
            if (pending == 0) {
                pthread_mutex_unlock(&g_wpa_ctrl_mutex);
                /* 每 3 秒巡检一次 STATUS 与 IPv4，防止错失开机瞬间关联事件导致漏拿 IP */
                if (++sync_ticks >= 300) {
                    sync_ticks = 0;
                    wpa_manager_wifi_status();
                }
                osal_thread_sleep(10);
                continue;
            }

            char buf[512];
            size_t len = sizeof(buf) - 1;
            int recv_ret = wpa_ctrl_recv(g_pstWpaCtrl, buf, &len);
            pthread_mutex_unlock(&g_wpa_ctrl_mutex);

            if (recv_ret == 0) {
                buf[len] = '\0';
                if (strstr(buf, "CTRL-EVENT-CONNECTED")) {
                    g_last_dhcp_time = 0;
                    ensure_dhcp_if_needed();
                    wpa_manager_wifi_save_config();
                    g_connect_status = WPA_WIFI_CONNECT;
                } else if (strstr(buf, "CTRL-EVENT-DISCONNECTED") != NULL) {
                    g_connect_status = WPA_WIFI_DISCONNECT;
                    (void)system("killall udhcpc 2>/dev/null");
                } else if (strstr(buf, "CTRL-EVENT-SSID-TEMP-DISABLED")) {
                    g_connect_status = WPA_WIFI_WRONG_KEY;
                }
                if (connect_status_func != NULL)
                    connect_status_func(g_connect_status);
            }
        } else {
            pthread_mutex_unlock(&g_wpa_ctrl_mutex);
        }
        osal_thread_sleep(10);
    }
    return NULL;
}

void wpa_manager_add_callback(wifi_status_callback_fun wifi_status_f,
                              connect_status_callback_fun connect_status_f)
{
    wifi_status_func = wifi_status_f;
    connect_status_func = connect_status_f;
    if (connect_status_func && g_connect_status != WPA_WIFI_INACTIVE)
        connect_status_func(g_connect_status);
}

int wpa_manager_open(void)
{
    return osal_thread_create(&event_thread, wpa_manager_event_thread, NULL);
}
