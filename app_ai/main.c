/**
 * @file app_ai/main.c
 * @brief 小智 AI 语音与音频焦点主控进程 (三进程架构：demo + app_ai + app_bt)
 */

#include <arpa/inet.h>
#include <curl/curl.h>
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/file.h>
#include <unistd.h>

#include "ipc.h"
#include "xiaozhi_audio.h"
#include "xiaozhi_client.h"
#include "xiaozhi_iot.h"
#include "xiaozhi_mcp_local.h"
#include "xiaozhi_message.h"

xiaozhi_client_t g_client;
xiaozhi_client_t *g_client_instance = &g_client;

volatile const char *g_debug_marker = "START";
static _Atomic int g_running = 1;
int g_ignore_audio = 0;

static pthread_t g_ipc_rx_th;
static int g_ipc_rx_started = 0;

static void crash_handler(int sig)
{
    char hdr[192];
    int hdr_len = snprintf(hdr, sizeof(hdr),
                           "=== AI CRASH sig=%d marker=%s ===\n",
                           sig, (const char *)g_debug_marker);

    int fd = open("/mnt/UDISK/crash.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (hdr_len > 0)
            (void)write(fd, hdr, (size_t)hdr_len);

        /* 保留调用栈，配合 build/app_ai/app_ai.debug 做 addr2line。
         * T113 是 EXEC 非 PIE，地址可直接回查。 */
        void *frames[32];
        int nframes = backtrace(frames, (int)(sizeof(frames) / sizeof(frames[0])));
        if (nframes > 0)
            backtrace_symbols_fd(frames, nframes, fd);

        fsync(fd);
        close(fd);
    }
    _exit(128 + sig);
}

static void signal_handler(int sig)
{
    (void)sig;
    g_running = 0;
}

static const char *current_state_text(void)
{
    switch (g_client.state) {
    case XIAOZHI_STATE_WAITING_ACTIVATION: return "请在小智App输入激活码";
    case XIAOZHI_STATE_LISTENING:          return "正在聆听...";
    case XIAOZHI_STATE_PROCESSING:         return "思考中...";
    case XIAOZHI_STATE_SPEAKING:           return "AI 正在回答...";
    case XIAOZHI_STATE_WS_CONNECTED:       return "等待唤醒...";
    default:                               return "连接就绪，请说 hello computer 唤醒";
    }
}

/* 后台监听 app_bt 与 demo 发来的焦点确认、蓝牙曲目状态及触控唤醒事件 */
static void *ai_ipc_rx_thread(void *arg)
{
    (void)arg;
    while (g_running) {
        xz_ipc_msg_t msg;
        if (xz_ipc_poll_recv(&msg, 300) <= 0)
            continue;

        switch (msg.type) {
        case IPC_SYS_SYNC_REQ:
            if (msg.sender == XZ_EP_UI)
                ipc_send_status_to_ui(current_state_text());
            break;
        case IPC_BT_STATE:
            xiaozhi_mcp_update_bt_state(&msg);
            xiaozhi_audio_set_bt_streaming(msg.streaming);
            break;
        case IPC_BT_TRACK:
            xiaozhi_mcp_update_bt_track(&msg);
            break;
        case IPC_BT_FOCUS_ACK:
            xiaozhi_audio_on_focus_ack(msg.seq, msg.arg1);
            break;
        case IPC_UI_KWS_MODE:
            xiaozhi_audio_set_kws_disable_on_bt(msg.arg1);
            break;
        default:
            break;
        }
    }
    return NULL;
}

static void on_state_change(xiaozhi_state_t state)
{
    switch (state) {
    case XIAOZHI_STATE_WS_CONNECTED:
        ipc_send_status_to_ui("等待唤醒...");
        break;
    case XIAOZHI_STATE_LISTENING:
        ipc_send_status_to_ui("正在聆听...");
        break;
    case XIAOZHI_STATE_SPEAKING:
        ipc_send_status_to_ui("AI 正在回答...");
        break;
    case XIAOZHI_STATE_ERROR:
        ipc_send_status_to_ui("发生错误");
        break;
    default:
        break;
    }
}

static void on_stt(const char *text, int is_final)
{
    (void)is_final;
    if (text && text[0] != '\0') {
        printf("\n[你]: %s\n", text);
        ipc_send_asr_result_to_ui(text);
    }
}

static void on_llm(const char *text, const char *emotion)
{
    if (text && text[0] != '\0') {
        printf("[AI]: %s\n", text);
        ipc_send_llm_reply_to_ui(text, emotion);
    }
}

static void on_audio_received(const uint8_t *data, size_t len)
{
    xiaozhi_audio_on_received(data, len);
}

static void app_ai_on_hello_done(void)
{
    printf("[AI] hello 握手成功 (MCP enabled)，等待唤醒...\n");
    g_client.listening = 0;
    xiaozhi_send_iot_descriptors(&g_client);
}

static int acquire_single_instance(void)
{
    int fd = open("/tmp/app_ai.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return -1;
    }
    if (ftruncate(fd, 0) == 0)
        dprintf(fd, "%d\n", (int)getpid());
    return fd; /* 故意不关闭：进程退出时内核自动释放 flock */
}

int main(void)
{
    int exit_code = 0;
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP,  SIG_IGN);
    signal(SIGINT,  signal_handler);
    signal(SIGTERM, signal_handler);
    signal(SIGSEGV, crash_handler);
    signal(SIGABRT, crash_handler);
    signal(SIGILL,  crash_handler);
    signal(SIGBUS,  crash_handler);

    printf("==========================================\n");
    printf("  小智AI 语音与MCP主控进程 (app_ai)\n");
    printf("==========================================\n");

    if (acquire_single_instance() < 0) {
        fprintf(stderr, "[AI] 已有 app_ai 实例在运行，本进程退出\n");
        return 0;
    }

    curl_global_init(CURL_GLOBAL_ALL);

    if (ipc_init() != 0)
        return -1;

    if (xiaozhi_audio_init() != 0) {
        ipc_destroy();
        return -1;
    }

    if (xiaozhi_init(&g_client) != 0) {
        xiaozhi_audio_destroy();
        ipc_destroy();
        return -1;
    }

    if (pthread_create(&g_ipc_rx_th, NULL, ai_ipc_rx_thread, NULL) == 0)
        g_ipc_rx_started = 1;
    else {
        fprintf(stderr, "[IPC] receiver startup failed\n");
        exit_code = -1;
        goto cleanup;
    }

    /* app_ai 可能比 app_bt 晚启动，主动要一份 BT 当前状态，避免 g_bt_streaming 一直误判为 0 */
    xz_ipc_request_sync();

    g_client.callbacks.on_state_change = on_state_change;
    g_client.callbacks.on_stt          = on_stt;
    g_client.callbacks.on_llm          = on_llm;
    g_client.callbacks.on_audio        = on_audio_received;
    g_client.callbacks.on_iot          = xiaozhi_iot_handle_command;
    xiaozhi_message_set_hello_done_cb(app_ai_on_hello_done);

    /* 等待 wlan0 获取有效 IP */
    ipc_send_status_to_ui("正在等待 WiFi 网络...");
    int net_attempts = 0;
    while (g_running) {
        int net_ok = 0;
        int probe_sock = socket(AF_INET, SOCK_DGRAM, 0);
        if (probe_sock >= 0) {
            struct ifreq ifr;
            memset(&ifr, 0, sizeof(ifr));
            strncpy(ifr.ifr_name, "wlan0", IFNAMSIZ - 1);
            if (ioctl(probe_sock, SIOCGIFADDR, &ifr) == 0) {
                uint32_t ip = ntohl(((struct sockaddr_in *)&ifr.ifr_addr)->sin_addr.s_addr);
                if (ip != 0 && ip != 0x7f000001u)
                    net_ok = 1;
            }
            close(probe_sock);
        }
        if (net_ok)
            break;
        net_attempts++;
        char buf[48];
        snprintf(buf, sizeof(buf), "等待 WiFi IP... (%ds)", net_attempts * 2);
        ipc_send_status_to_ui(buf);
        sleep(2);
    }
    if (!g_running)
        goto cleanup;

    /* 激活设备 */
    ipc_send_status_to_ui("正在激活设备...");
    while (g_running) {
        int ret = xiaozhi_activate(&g_client);
        if (ret == 0)
            break;
        if (ret == 1) {
            char code_msg[64];
            snprintf(code_msg, sizeof(code_msg), "激活码: %s (请在App输入)", g_client.activation_code);
            printf("[AI] %s\n", code_msg);
            ipc_send_status_to_ui(code_msg);
        } else {
            ipc_send_status_to_ui("激活失败，重试中...");
        }
        sleep(5);
    }
    if (!g_running)
        goto cleanup;

    ipc_send_status_to_ui("正在连接云端...");
    if (xiaozhi_connect(&g_client) != 0) {
        ipc_send_status_to_ui("服务器连接失败");
        exit_code = -1;
        goto cleanup;
    }

    if (xiaozhi_audio_start_threads(&g_client) != 0) {
        exit_code = -1;
        goto cleanup;
    }

    ipc_send_status_to_ui("等待唤醒 (说 hello computer 或点麦克风)");

    int ws_fail_streak = 0;
    while (g_running) {
        xiaozhi_ws_service(&g_client.ws);
        xiaozhi_audio_check_turn_timeout(&g_client);

        if (g_client.ws.state == WS_STATE_READY) {
            ws_fail_streak = 0;
        } else if (g_client.ws.state == WS_STATE_ERROR || g_client.ws.state == WS_STATE_DISCONNECTED) {
            ws_fail_streak++;
            int backoff_ms = (ws_fail_streak == 1) ? 300 : (ws_fail_streak < 4 ? 1000 : 3000);
            printf("[AI] WebSocket 断开，释放焦点并 %dms 后重连...\n", backoff_ms);
            xiaozhi_audio_abort_and_release_focus(&g_client, "网络重连中...");
            usleep((useconds_t)backoff_ms * 1000);
            if (g_running)
                xiaozhi_connect(&g_client);
        }
        /* 注意：xiaozhi_ws_service 内部 lws_service(ctx, 10) 空闲时已在内核 poll 阻塞最多 10ms，
         * 有收发事件时 <0.1ms 立即返回；切勿再加 usleep(10000)，否则每收发一帧 Opus 都被人为卡 10ms！ */
    }

cleanup:
    g_running = 0;
    if (g_ipc_rx_started)
        pthread_join(g_ipc_rx_th, NULL);
    /* Audio workers may still send WebSocket frames until joined. */
    xiaozhi_audio_destroy();
    xiaozhi_destroy(&g_client);
    ipc_destroy();
    curl_global_cleanup();
    return exit_code;
}
