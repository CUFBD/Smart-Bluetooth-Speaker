/**
 * @file app_bt/main.c
 * @brief 独立蓝牙音频守护进程：等待 BTMG_ADAPTER_ON 稳态后配置名称与可发现、AVRCP 控歌、GPIO34 协同与焦点仲裁
 */

#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <time.h>
#include <unistd.h>

#include "app_bt_audio.h"
#include "ipc.h"

#define BT_CONN_CONNECTED       2
#define BT_AUDIO_STARTED        2
#define BT_PLAYSTATE_PLAYING    1
#define FOCUS_WATCHDOG_MS       60000ULL
#define DISC_REFRESH_MS         90000ULL

static volatile int g_running = 1;
static volatile int g_adapter_ready_pending = 0;
static int g_discoverable_configured = 0;
static uint64_t g_adapter_on_ms = 0;
static uint64_t g_last_disc_refresh_ms = 0;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static struct {
    uint8_t connected;
    uint8_t discoverable;
    uint8_t streaming;
    uint8_t vol_pct;
    int32_t play_state;
    int32_t pos_ms;
    int32_t len_ms;
    char    peer_name[64];
    char    title[256];
    char    artist[128];
    char    album[128];
} g_bt = { .discoverable = 1, .vol_pct = 75 };

static volatile int g_ai_holding_focus = 0;
static int g_was_playing_before_ai = 0;
static uint64_t g_focus_acquire_ms = 0;
static int g_deferred_cmd = 0;

static uint64_t now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

static void set_amp_if_owned(int turn_on)
{
    if (g_ai_holding_focus)
        return;
    int fd = open("/sys/class/gpio/gpio34/value", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        (void)write(fd, turn_on ? "0" : "1", 1);
        close(fd);
    }
}

static void build_state_msg(xz_ipc_msg_t *m)
{
    memset(m, 0, sizeof(*m));
    m->type = IPC_BT_STATE;
    pthread_mutex_lock(&g_lock);
    m->connected    = g_bt.connected;
    m->discoverable = g_bt.discoverable;
    m->streaming    = g_bt.streaming;
    m->vol_pct      = g_bt.vol_pct;
    m->arg2         = g_bt.play_state;
    snprintf(m->peer_name, sizeof(m->peer_name), "%s", g_bt.peer_name);
    pthread_mutex_unlock(&g_lock);
}

static void build_track_msg(xz_ipc_msg_t *m)
{
    memset(m, 0, sizeof(*m));
    m->type = IPC_BT_TRACK;
    pthread_mutex_lock(&g_lock);
    m->arg2 = g_bt.len_ms;
    snprintf(m->text,   sizeof(m->text),   "%s", g_bt.title);
    snprintf(m->artist, sizeof(m->artist), "%s", g_bt.artist);
    snprintf(m->album,  sizeof(m->album),  "%s", g_bt.album);
    pthread_mutex_unlock(&g_lock);
}

static void broadcast_state(void)
{
    xz_ipc_msg_t m;
    build_state_msg(&m);
    xz_ipc_broadcast_others(&m);
}

static void broadcast_track(void)
{
    xz_ipc_msg_t m;
    build_track_msg(&m);
    xz_ipc_broadcast_others(&m);
}

/* ======== libbtmg 回调 (不在 DBus 回调线程内同步重入调配置接口) ======== */
static void cb_adapter_on(const char *addr, const char *alias)
{
    printf("[app_bt] cb_adapter_on: addr=%s alias=%s -> scheduling discoverable setup\n",
           addr ? addr : "", alias ? alias : "");
    g_adapter_on_ms = now_ms();
    g_adapter_ready_pending = 1;
}

static void cb_conn_state(const char *addr, int state)
{
    (void)addr;
    pthread_mutex_lock(&g_lock);
    if (state == BT_CONN_CONNECTED) {
        g_bt.connected = 1;
        app_bt_audio_get_peer_name(g_bt.peer_name, sizeof(g_bt.peer_name));
    } else if (state == 0) {
        g_bt.connected  = 0;
        /* 不要在这里清 streaming：部分手机/BlueZ 会在 A2DP 仍推流时先报 conn_state=0，
         * 清掉后 app_ai 会误判“没在放歌”，唤醒时就不静音/不暂停。 */
        g_bt.play_state = 0;
        g_bt.pos_ms     = 0;
        g_bt.len_ms     = 0;
        g_bt.peer_name[0] = '\0';
        g_bt.title[0]     = '\0';
        g_bt.artist[0]    = '\0';
        g_bt.album[0]     = '\0';
    }
    int streaming = g_bt.streaming;
    pthread_mutex_unlock(&g_lock);

    if (!streaming)
        set_amp_if_owned(0);
    broadcast_state();
    if (state == 0)
        broadcast_track();
}

static void cb_audio_state(const char *addr, int state)
{
    (void)addr;
    int started = (state == BT_AUDIO_STARTED) ? 1 : 0;
    pthread_mutex_lock(&g_lock);
    g_bt.streaming = (uint8_t)started;
    /* A2DP 已经在推流，说明手机一定连着；有的手机在 app_bt 启动前就连上，
     * 不会再补发 conn_state=CONNECTED，connected 会一直是 0。 */
    if (started)
        g_bt.connected = 1;
    pthread_mutex_unlock(&g_lock);

    set_amp_if_owned(started);
    broadcast_state();
}

static void cb_play_state(const char *addr, int play_state)
{
    (void)addr;
    pthread_mutex_lock(&g_lock);
    g_bt.play_state = play_state;
    pthread_mutex_unlock(&g_lock);

    broadcast_state();
}

static void cb_play_pos(const char *addr, int song_len_ms, int song_pos_ms)
{
    (void)addr;
    xz_ipc_msg_t m;
    memset(&m, 0, sizeof(m));
    m.type = IPC_BT_POS;

    pthread_mutex_lock(&g_lock);
    if (song_len_ms > 0)
        g_bt.len_ms = song_len_ms;
    g_bt.pos_ms = song_pos_ms;
    m.arg1 = g_bt.pos_ms;
    m.arg2 = g_bt.len_ms;
    pthread_mutex_unlock(&g_lock);

    (void)xz_ipc_send(XZ_EP_UI, &m);
}

static void cb_track(const char *addr, const char *title, const char *artist,
                     const char *album, const char *tn, const char *nt,
                     const char *genre, int duration_ms)
{
    (void)addr; (void)tn; (void)nt; (void)genre;
    pthread_mutex_lock(&g_lock);
    int same_song = (g_bt.artist[0] && artist && strcmp(g_bt.artist, artist) == 0 &&
                     strcmp(g_bt.album, album ? album : "") == 0);
    snprintf(g_bt.title,  sizeof(g_bt.title),  "%s", title  ? title  : "");
    snprintf(g_bt.artist, sizeof(g_bt.artist), "%s", artist ? artist : "");
    snprintf(g_bt.album,  sizeof(g_bt.album),  "%s", album  ? album  : "");
    if (duration_ms > 0)
        g_bt.len_ms = duration_ms;
    else if (!same_song)
        g_bt.len_ms = 0;
    pthread_mutex_unlock(&g_lock);

    broadcast_track();
}

static void cb_volume(const char *addr, unsigned int raw_vol)
{
    (void)addr;
    unsigned int pct = (raw_vol <= 16) ? (raw_vol * 100U / 16U)
                                       : ((raw_vol > 127 ? 127U : raw_vol) * 100U / 127U);
    pthread_mutex_lock(&g_lock);
    g_bt.vol_pct = (uint8_t)pct;
    pthread_mutex_unlock(&g_lock);
    broadcast_state();
}

static void handle_bt_cmd(xz_bt_cmd_t cmd)
{
    if (cmd == BT_CMD_PAUSE || cmd == BT_CMD_DISCONNECT)
        g_deferred_cmd = 0;
    if (g_ai_holding_focus &&
        (cmd == BT_CMD_PLAY || cmd == BT_CMD_NEXT || cmd == BT_CMD_PREV)) {
        g_deferred_cmd = (int)cmd;
        return;
    }

    switch (cmd) {
    case BT_CMD_PLAY:        (void)app_bt_audio_ctrl(APP_BT_CTRL_PLAY);       break;
    case BT_CMD_PAUSE:       (void)app_bt_audio_ctrl(APP_BT_CTRL_PAUSE);      break;
    case BT_CMD_NEXT:        (void)app_bt_audio_ctrl(APP_BT_CTRL_NEXT);       break;
    case BT_CMD_PREV:        (void)app_bt_audio_ctrl(APP_BT_CTRL_PREV);       break;
    case BT_CMD_VOL_UP:      (void)app_bt_audio_ctrl(APP_BT_CTRL_VOL_UP);     break;
    case BT_CMD_VOL_DOWN:    (void)app_bt_audio_ctrl(APP_BT_CTRL_VOL_DOWN);   break;
    case BT_CMD_DISCONNECT:  (void)app_bt_audio_ctrl(APP_BT_CTRL_DISCONNECT); break;
    case BT_CMD_SET_DISC_ON:
    case BT_CMD_SET_DISC_OFF: {
        bool on = (cmd == BT_CMD_SET_DISC_ON);
        app_bt_audio_set_discoverable(on);
        pthread_mutex_lock(&g_lock);
        g_bt.discoverable = on ? 1 : 0;
        pthread_mutex_unlock(&g_lock);
        g_last_disc_refresh_ms = now_ms();
        broadcast_state();
        break;
    }
    default: break;
    }
}

static void handle_focus_acquire(uint32_t seq)
{
    pthread_mutex_lock(&g_lock);
    int connected = g_bt.connected;
    int streaming = g_bt.streaming;
    int play_state = g_bt.play_state;
    pthread_mutex_unlock(&g_lock);
    if (!g_ai_holding_focus)
        g_was_playing_before_ai = streaming || play_state == BT_PLAYSTATE_PLAYING;
    g_ai_holding_focus = 1;
    g_focus_acquire_ms = now_ms();
    printf("[app_bt] Mix acquire seq=%u connected=%d streaming=%d\n", seq, connected, streaming);
    app_bt_audio_set_ducked(true);

    xz_ipc_msg_t ack;
    memset(&ack, 0, sizeof(ack));
    ack.type = IPC_BT_FOCUS_ACK;
    ack.seq  = seq;
    ack.arg1 = g_was_playing_before_ai;
    (void)xz_ipc_send(XZ_EP_AI, &ack);
}

static void handle_focus_release(xz_focus_policy_t policy)
{
    g_was_playing_before_ai = 0;
    g_ai_holding_focus = 0;
    int deferred = g_deferred_cmd;
    g_deferred_cmd = 0;
    app_bt_audio_set_ducked(false);

    pthread_mutex_lock(&g_lock);
    int connected = g_bt.connected;
    int streaming = g_bt.streaming;
    pthread_mutex_unlock(&g_lock);
    printf("[app_bt] Mix release policy=%d streaming=%d deferred=%d\n",
           policy, streaming, deferred);
    set_amp_if_owned(streaming);
    // Continuous playback needs no AVRCP command. Only honor explicit requests.
    if (!connected) return;
    if (deferred)
        handle_bt_cmd((xz_bt_cmd_t)deferred);
    else if (policy == FOCUS_FORCE_PLAY && !streaming)
        handle_bt_cmd(BT_CMD_PLAY);
}

static void handle_sync_req(xz_ep_t requester)
{
    xz_ipc_msg_t m;
    build_state_msg(&m);
    (void)xz_ipc_send(requester, &m);
    build_track_msg(&m);
    (void)xz_ipc_send(requester, &m);
    if (requester == XZ_EP_UI) {
        memset(&m, 0, sizeof(m));
        m.type = IPC_BT_POS;
        pthread_mutex_lock(&g_lock);
        m.arg1 = g_bt.pos_ms;
        m.arg2 = g_bt.len_ms;
        pthread_mutex_unlock(&g_lock);
        (void)xz_ipc_send(XZ_EP_UI, &m);
    }
}

static void on_sig(int sig)
{
    (void)sig;
    g_running = 0;
}

static int acquire_single_instance(void)
{
    int fd = open("/tmp/app_bt.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return -1;
    }
    if (ftruncate(fd, 0) == 0)
        dprintf(fd, "%d\n", (int)getpid());
    return fd;
}

int main(void)
{
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP,  SIG_IGN);
    signal(SIGINT,  on_sig);
    signal(SIGTERM, on_sig);

    printf("==========================================\n");
    printf("  小智蓝牙音频守护进程 (app_bt)\n");
    printf("==========================================\n");

    if (acquire_single_instance() < 0) {
        fprintf(stderr, "[app_bt] 已有实例在运行，本进程退出\n");
        return 0;
    }

    if (xz_ipc_init(XZ_EP_BT) != 0)
        return -1;

    static const app_bt_audio_observer_t obs = {
        .on_adapter_on  = cb_adapter_on,
        .on_conn_state  = cb_conn_state,
        .on_audio_state = cb_audio_state,
        .on_play_state  = cb_play_state,
        .on_play_pos    = cb_play_pos,
        .on_track       = cb_track,
        .on_volume      = cb_volume,
    };

    if (app_bt_audio_init("XIAOZHI_SPEAKER", &obs) != 0) {
        fprintf(stderr, "[app_bt] app_bt_audio_init failed\n");
        xz_ipc_destroy();
        return -1;
    }

    broadcast_state();

    while (g_running) {
        xz_ipc_msg_t msg;
        if (xz_ipc_poll_recv(&msg, 300) > 0) {
            switch (msg.type) {
            case IPC_SYS_SYNC_REQ:
                if (msg.sender == XZ_EP_UI || msg.sender == XZ_EP_AI)
                    handle_sync_req((xz_ep_t)msg.sender);
                break;
            case IPC_BT_CMD:
                handle_bt_cmd((xz_bt_cmd_t)msg.arg1);
                break;
            case IPC_AI_FOCUS_ACQUIRE:
                handle_focus_acquire(msg.seq);
                break;
            case IPC_AI_FOCUS_KEEPALIVE:
                if (g_ai_holding_focus)
                    g_focus_acquire_ms = now_ms();
                break;
            case IPC_AI_FOCUS_RELEASE:
                handle_focus_release((xz_focus_policy_t)msg.arg1);
                break;
            default:
                break;
            }
        }

        uint64_t now = now_ms();

        /* 兜底检测：若 adapter_state_cb 已就绪或轮询发现 ADAPTER_ON，延迟 600ms 待 bluealsa 稳态后开启可发现 */
        if (!g_discoverable_configured && app_bt_audio_is_adapter_on()) {
            if (g_adapter_on_ms == 0)
                g_adapter_on_ms = now;
            if (now - g_adapter_on_ms >= 600) {
                if (app_bt_audio_start() == 0) {
                    g_discoverable_configured = 1;
                    g_adapter_ready_pending = 0;
                    g_last_disc_refresh_ms = now;
                    pthread_mutex_lock(&g_lock);
                    g_bt.discoverable = 1;
                    pthread_mutex_unlock(&g_lock);
                    broadcast_state();
                    printf("[app_bt] Bluetooth speaker is now DISCOVERABLE as XIAOZHI_SPEAKER\n");
                }
            }
        } else if (g_adapter_ready_pending && now - g_adapter_on_ms >= 600) {
            g_adapter_ready_pending = 0;
            (void)app_bt_audio_start();
            g_discoverable_configured = 1;
            g_last_disc_refresh_ms = now;
            broadcast_state();
        }

        /* 周期续期可发现状态，防止 BlueZ 默认 180s DiscoverableTimeout 自动隐藏蓝牙 */
        if (g_discoverable_configured && !g_bt.connected && g_bt.discoverable &&
            (now - g_last_disc_refresh_ms >= DISC_REFRESH_MS)) {
            (void)app_bt_audio_start();
            g_last_disc_refresh_ms = now;
        }

        app_bt_audio_set_ducked(g_ai_holding_focus != 0);

        if (g_ai_holding_focus && (now - g_focus_acquire_ms > FOCUS_WATCHDOG_MS)) {
            fprintf(stderr, "[app_bt] Focus watchdog timeout (60s), reclaiming audio focus\n");
            handle_focus_release(FOCUS_STAY_PAUSED);
        }
    }

    app_bt_audio_set_ducked(false);
    app_bt_audio_deinit();
    xz_ipc_destroy();
    return 0;
}
