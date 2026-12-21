#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "app_bt_audio.h"

#ifdef SIMULATOR_LINUX

static app_bt_audio_observer_t g_sim_obs;
static volatile int g_sim_run = 0;
static volatile int g_sim_playing = 1;
static volatile int g_sim_conn = 1;
static volatile int g_sim_idx = 0;
static volatile int g_sim_pos = 0;
static unsigned int g_sim_vol = 12;
static pthread_t g_sim_th;

static const struct { const char *lyric; const char *artist; const char *album; int len_ms; } k_sim_tracks[] = {
    { "窗外的麻雀 在电线杆上多嘴", "七里香 - 周杰伦", "七里香", 299000 },
    { "天青色等烟雨 而我在等你",   "青花瓷 - 周杰伦", "我很忙", 239000 },
};

static void *sim_worker(void *arg)
{
    (void)arg;
    if (g_sim_obs.on_adapter_on)  g_sim_obs.on_adapter_on("AA:BB:CC:11:22:33", "XIAOZHI_SPEAKER");
    if (g_sim_obs.on_conn_state)  g_sim_obs.on_conn_state("11:22:33:44:55:66", 2);
    if (g_sim_obs.on_volume)      g_sim_obs.on_volume("11:22:33:44:55:66", g_sim_vol);
    if (g_sim_obs.on_play_state)  g_sim_obs.on_play_state("11:22:33:44:55:66", 1);
    if (g_sim_obs.on_audio_state) g_sim_obs.on_audio_state("11:22:33:44:55:66", 2);
    if (g_sim_obs.on_track) {
        g_sim_obs.on_track("11:22:33:44:55:66", k_sim_tracks[0].lyric,
                           k_sim_tracks[0].artist, k_sim_tracks[0].album,
                           "1", "2", "Pop", k_sim_tracks[0].len_ms);
    }

    while (g_sim_run) {
        sleep(1);
        if (g_sim_conn && g_sim_playing) {
            int len = k_sim_tracks[g_sim_idx].len_ms;
            g_sim_pos = (g_sim_pos + 1000) % len;
            if (g_sim_obs.on_play_pos)
                g_sim_obs.on_play_pos("11:22:33:44:55:66", len, g_sim_pos);
        }
    }
    return NULL;
}

int app_bt_audio_init(const char *alias, const app_bt_audio_observer_t *obs)
{
    (void)alias;
    if (obs) g_sim_obs = *obs;
    g_sim_run = 1;
    pthread_create(&g_sim_th, NULL, sim_worker, NULL);
    return 0;
}

void app_bt_audio_deinit(void)
{
    if (g_sim_run) {
        g_sim_run = 0;
        pthread_join(g_sim_th, NULL);
    }
}

int  app_bt_audio_init_async(const char *alias, const app_bt_audio_observer_t *obs) { return app_bt_audio_init(alias, obs); }
int  app_bt_audio_start(void) { return 0; }
int  app_bt_audio_stop(void) { g_sim_conn = 0; return 0; }
void app_bt_audio_set_discoverable(bool on) { (void)on; }
void app_bt_audio_set_observer(const app_bt_audio_observer_t *obs) { if (obs) g_sim_obs = *obs; }
void app_bt_audio_clear_observer(void) { memset(&g_sim_obs, 0, sizeof(g_sim_obs)); }
bool app_bt_audio_is_adapter_on(void) { return true; }
void app_bt_audio_set_ducked(bool mute) { (void)mute; }
bool app_bt_audio_is_connected(void) { return g_sim_conn != 0; }
void app_bt_audio_get_peer_name(char *out, size_t len) { if (out && len) snprintf(out, len, "%s", g_sim_conn ? "Simulator Phone" : ""); }

int app_bt_audio_ctrl(app_bt_ctrl_t cmd)
{
    if (!g_sim_conn) return -1;
    switch (cmd) {
    case APP_BT_CTRL_PLAY:
        g_sim_playing = 1;
        if (g_sim_obs.on_play_state)  g_sim_obs.on_play_state("11:22:33:44:55:66", 1);
        if (g_sim_obs.on_audio_state) g_sim_obs.on_audio_state("11:22:33:44:55:66", 2);
        break;
    case APP_BT_CTRL_PAUSE:
        g_sim_playing = 0;
        if (g_sim_obs.on_play_state)  g_sim_obs.on_play_state("11:22:33:44:55:66", 2);
        if (g_sim_obs.on_audio_state) g_sim_obs.on_audio_state("11:22:33:44:55:66", 0);
        break;
    case APP_BT_CTRL_NEXT:
    case APP_BT_CTRL_PREV:
        g_sim_idx = (g_sim_idx + 1) % 2;
        g_sim_pos = 0;
        g_sim_playing = 1;
        if (g_sim_obs.on_track) {
            g_sim_obs.on_track("11:22:33:44:55:66", k_sim_tracks[g_sim_idx].lyric,
                               k_sim_tracks[g_sim_idx].artist, k_sim_tracks[g_sim_idx].album,
                               "1", "2", "Pop", k_sim_tracks[g_sim_idx].len_ms);
        }
        if (g_sim_obs.on_play_state)  g_sim_obs.on_play_state("11:22:33:44:55:66", 1);
        if (g_sim_obs.on_audio_state) g_sim_obs.on_audio_state("11:22:33:44:55:66", 2);
        break;
    case APP_BT_CTRL_VOL_UP:
        if (g_sim_vol < 16) g_sim_vol++;
        if (g_sim_obs.on_volume) g_sim_obs.on_volume("11:22:33:44:55:66", g_sim_vol);
        break;
    case APP_BT_CTRL_VOL_DOWN:
        if (g_sim_vol > 0) g_sim_vol--;
        if (g_sim_obs.on_volume) g_sim_obs.on_volume("11:22:33:44:55:66", g_sim_vol);
        break;
    case APP_BT_CTRL_DISCONNECT:
        g_sim_conn = 0;
        g_sim_playing = 0;
        if (g_sim_obs.on_audio_state) g_sim_obs.on_audio_state("11:22:33:44:55:66", 1);
        if (g_sim_obs.on_conn_state)  g_sim_obs.on_conn_state("11:22:33:44:55:66", 0);
        break;
    }
    return 0;
}

#else

#include "bt_manager.h"
#include "bt_log.h"

typedef struct {
    char alias[64];
    app_bt_audio_observer_t obs;
    int has_obs;
} _bt_init_args_t;

static volatile int g_shutting_down = 0;
static volatile int g_running = 0;
static volatile int g_adapter_on = 0;
static btmg_callback_t *g_cb = NULL;
static app_bt_audio_observer_t g_obs;
static pthread_mutex_t g_obs_lock = PTHREAD_MUTEX_INITIALIZER;

static char g_target_alias[64] = "XIAOZHI_SPEAKER";
static char g_peer_addr[18] = {0};
static char g_peer_name[64] = {0};
static volatile int g_has_peer = 0;
static int g_ducked_vol = -1;
static int g_saved_a2dp_vol = -1;
static char g_ducked_peer[18];

static inline void _obs_snapshot(app_bt_audio_observer_t *dst)
{
    pthread_mutex_lock(&g_obs_lock);
    *dst = g_obs;
    pthread_mutex_unlock(&g_obs_lock);
}

void app_bt_audio_set_observer(const app_bt_audio_observer_t *obs)
{
    pthread_mutex_lock(&g_obs_lock);
    if (obs)
        g_obs = *obs;
    else
        memset(&g_obs, 0, sizeof(g_obs));
    pthread_mutex_unlock(&g_obs_lock);
}

void app_bt_audio_clear_observer(void)
{
    app_bt_audio_set_observer(NULL);
}

static void clear_all_callbacks(void)
{
    if (!g_cb) return;
    memset(&g_cb->btmg_adapter_cb,     0, sizeof(g_cb->btmg_adapter_cb));
    memset(&g_cb->btmg_gap_cb,         0, sizeof(g_cb->btmg_gap_cb));
    memset(&g_cb->btmg_agent_cb,       0, sizeof(g_cb->btmg_agent_cb));
    memset(&g_cb->btmg_a2dp_sink_cb,   0, sizeof(g_cb->btmg_a2dp_sink_cb));
    memset(&g_cb->btmg_a2dp_source_cb, 0, sizeof(g_cb->btmg_a2dp_source_cb));
    memset(&g_cb->btmg_avrcp_cb,       0, sizeof(g_cb->btmg_avrcp_cb));
    memset(&g_cb->btmg_hfp_hf_cb,      0, sizeof(g_cb->btmg_hfp_hf_cb));
    memset(&g_cb->btmg_spp_client_cb,  0, sizeof(g_cb->btmg_spp_client_cb));
    memset(&g_cb->btmg_spp_server_cb,  0, sizeof(g_cb->btmg_spp_server_cb));
}

static void adapter_state_cb(btmg_adapter_state_t status)
{
    if (g_shutting_down) return;
    app_bt_audio_observer_t obs;
    _obs_snapshot(&obs);

    if (status == BTMG_ADAPTER_ON) {
        char addr[18] = {0};
        char alias[64] = {0};
        bt_manager_get_adapter_address(addr);
        bt_manager_get_adapter_name(alias);
        BT_LOGI("Adapter ON addr=%s cur_alias=%s", addr, alias);

        bt_manager_agent_set_io_capability(BTMG_IO_CAP_NOINPUTNOOUTPUT);
        g_adapter_on = 1;

        /* 注意：不在 DBus 回调栈内重入执行 set_scan_mode，交由主循环延迟 500ms 稳态配置 */
        if (obs.on_adapter_on)
            obs.on_adapter_on(addr, alias);
    } else if (status == BTMG_ADAPTER_OFF) {
        BT_LOGI("Adapter OFF");
        g_adapter_on = 0;
        if (obs.on_adapter_off)
            obs.on_adapter_off();
    }
}

static void a2dp_sink_conn_state_cb(const char *addr, btmg_a2dp_sink_connection_state_t state)
{
    if (g_shutting_down) return;
    BT_LOGI("A2DP conn state %d: %s", (int)state, addr ? addr : "?");

    pthread_mutex_lock(&g_obs_lock);
    if (state == BTMG_A2DP_SINK_CONNECTED && addr) {
        snprintf(g_peer_addr, sizeof(g_peer_addr), "%s", addr);
        g_peer_name[0] = '\0';
        if (bt_manager_get_device_name(addr, g_peer_name) != 0 || g_peer_name[0] == '\0')
            snprintf(g_peer_name, sizeof(g_peer_name), "%s", addr);
        g_has_peer = 1;
    } else if (state == BTMG_A2DP_SINK_DISCONNECTED) {
        g_peer_addr[0] = '\0';
        g_peer_name[0] = '\0';
        g_has_peer = 0;
    }
    pthread_mutex_unlock(&g_obs_lock);

    if (state == BTMG_A2DP_SINK_DISCONNECTED && g_adapter_on) {
        bt_manager_set_scan_mode(g_running ? BTMG_SCAN_MODE_CONNECTABLE_DISCOVERABLE
                                           : BTMG_SCAN_MODE_NONE);
    }

    app_bt_audio_observer_t obs;
    _obs_snapshot(&obs);
    if (obs.on_conn_state)
        obs.on_conn_state(addr, (int)state);
}

static void a2dp_sink_audio_state_cb(const char *addr, btmg_a2dp_sink_audio_state_t state)
{
    if (g_shutting_down) return;
    BT_LOGI("A2DP audio state %d: %s", (int)state, addr ? addr : "?");
    app_bt_audio_observer_t obs;
    _obs_snapshot(&obs);
    if (obs.on_audio_state)
        obs.on_audio_state(addr, (int)state);
}

static void avrcp_play_state_cb(const char *addr, btmg_avrcp_play_state_t state)
{
    if (g_shutting_down) return;
    BT_LOGI("Play state %d: %s", (int)state, addr ? addr : "?");
    app_bt_audio_observer_t obs;
    _obs_snapshot(&obs);
    if (obs.on_play_state)
        obs.on_play_state(addr, (int)state);
}

static void avrcp_play_pos_cb(const char *addr, int song_len, int song_pos)
{
    if (g_shutting_down) return;
    app_bt_audio_observer_t obs;
    _obs_snapshot(&obs);
    if (obs.on_play_pos)
        obs.on_play_pos(addr, song_len, song_pos);
}

static void avrcp_track_changed_cb(const char *addr, btmg_track_info_t info)
{
    if (g_shutting_down) return;
    const char *title  = info.title[0]      ? info.title      : "";
    const char *artist = info.artist[0]     ? info.artist     : "";
    const char *album  = info.album[0]      ? info.album      : "";
    const char *tn     = info.track_num[0]  ? info.track_num  : "";
    const char *nt     = info.num_tracks[0] ? info.num_tracks : "";
    const char *genre  = info.genre[0]      ? info.genre      : "";
    int dur_ms         = info.duration[0]   ? atoi(info.duration) : 0;

    BT_LOGI("TrackChanged: title=\"%s\" artist=\"%s\" album=\"%s\" dur=%d",
            title, artist, album, dur_ms);

    app_bt_audio_observer_t obs;
    _obs_snapshot(&obs);
    if (obs.on_track)
        obs.on_track(addr, title, artist, album, tn, nt, genre, dur_ms);
}

static void avrcp_volume_cb(const char *addr, unsigned int volume)
{
    if (g_shutting_down) return;
    BT_LOGI("Volume raw=%u : %s", volume, addr ? addr : "?");
    app_bt_audio_observer_t obs;
    _obs_snapshot(&obs);
    if (obs.on_volume)
        obs.on_volume(addr, volume);
}

int app_bt_audio_init(const char *alias, const app_bt_audio_observer_t *obs)
{
    if (g_cb) return 0;

    if (alias && alias[0])
        snprintf(g_target_alias, sizeof(g_target_alias), "%s", alias);

    memset(&g_obs, 0, sizeof(g_obs));
    app_bt_audio_set_observer(obs);

    bt_manager_set_loglevel(BTMG_LOG_LEVEL_WARNG);
    btmg_set_log_file_path("/tmp/btmg.log");

    if (bt_manager_preinit(&g_cb) != 0) {
        BT_LOGI("bt_manager_preinit failed");
        return -1;
    }

    bt_manager_enable_profile(BTMG_A2DP_SINK_ENABLE | BTMG_AVRCP_ENABLE);

    g_cb->btmg_adapter_cb.adapter_state_cb = adapter_state_cb;
    g_cb->btmg_a2dp_sink_cb.a2dp_sink_connection_state_cb = a2dp_sink_conn_state_cb;
    g_cb->btmg_a2dp_sink_cb.a2dp_sink_audio_state_cb = a2dp_sink_audio_state_cb;
    g_cb->btmg_avrcp_cb.avrcp_play_state_cb = avrcp_play_state_cb;
    g_cb->btmg_avrcp_cb.avrcp_play_position_cb = avrcp_play_pos_cb;
    g_cb->btmg_avrcp_cb.avrcp_track_changed_cb = avrcp_track_changed_cb;
    g_cb->btmg_avrcp_cb.avrcp_audio_volume_cb = avrcp_volume_cb;

    if (bt_manager_init(g_cb) != 0) {
        BT_LOGI("bt_manager_init failed");
        return -1;
    }

    g_running = 0;
    g_adapter_on = 0;
    g_peer_addr[0] = '\0';
    g_peer_name[0] = '\0';
    g_has_peer = 0;

    /* libbtmg 内部会异步调用 /etc/bluetooth/bt_init.sh start 拉起 rtk_hciattach + bluetoothd + bluealsa */
    BT_LOGI("Calling bt_manager_enable(true)...");
    int rc = bt_manager_enable(true);
    BT_LOGI("bt_manager_enable(true) returned %d", rc);
    return 0;
}

static void *bt_audio_init_process(void *arg)
{
    _bt_init_args_t *a = (_bt_init_args_t *)arg;
    const char *alias = (a && a->alias[0]) ? a->alias : NULL;
    const app_bt_audio_observer_t *obs = (a && a->has_obs) ? &a->obs : NULL;
    app_bt_audio_init(alias, obs);
    if (a) free(a);
    return NULL;
}

int app_bt_audio_init_async(const char *alias, const app_bt_audio_observer_t *obs)
{
    pthread_t th;
    _bt_init_args_t *a = (_bt_init_args_t *)calloc(1, sizeof(*a));
    if (!a) return -1;

    if (alias) snprintf(a->alias, sizeof(a->alias), "%s", alias);
    if (obs) {
        a->obs = *obs;
        a->has_obs = 1;
    }

    if (pthread_create(&th, NULL, bt_audio_init_process, a) != 0) {
        perror("pthread_create");
        free(a);
        return -1;
    }
    pthread_detach(th);
    return 0;
}

bool app_bt_audio_is_adapter_on(void)
{
    if (g_adapter_on)
        return true;
    if (g_cb && bt_manager_get_adapter_state() == BTMG_ADAPTER_ON) {
        g_adapter_on = 1;
        return true;
    }
    return false;
}

int app_bt_audio_start(void)
{
    if (!g_cb) return -1;
    if (!app_bt_audio_is_adapter_on()) {
        BT_LOGI("app_bt_audio_start deferred: adapter not ON yet");
        return -2;
    }

    bt_manager_agent_set_io_capability(BTMG_IO_CAP_NOINPUTNOOUTPUT);
    if (g_target_alias[0])
        bt_manager_set_adapter_name(g_target_alias);

    int rc = bt_manager_set_scan_mode(BTMG_SCAN_MODE_CONNECTABLE_DISCOVERABLE);
    g_running = 1;
    BT_LOGI("Adapter alias='%s', scan_mode=CONNECTABLE_DISCOVERABLE (rc=%d)", g_target_alias, rc);
    return rc;
}

int app_bt_audio_stop(void)
{
    if (!g_cb) return -1;

    char peer[18] = {0};
    pthread_mutex_lock(&g_obs_lock);
    if (g_has_peer)
        snprintf(peer, sizeof(peer), "%s", g_peer_addr);
    pthread_mutex_unlock(&g_obs_lock);

    if (peer[0]) {
        (void)bt_manager_disconnect(peer);
        BT_LOGI("disconnect %s", peer);
    }

    if (g_adapter_on)
        bt_manager_set_scan_mode(BTMG_SCAN_MODE_NONE);
    g_running = 0;
    BT_LOGI("audio stop: hidden");
    return 0;
}

void app_bt_audio_deinit(void)
{
    if (!g_cb) return;

    app_bt_audio_stop();

    g_shutting_down = 1;
    clear_all_callbacks();
    usleep(200 * 1000);

    /* 关键保护：不调用 bt_manager_enable(false)！
     * T113 板载 Realtek 蓝牙模组一旦切到 1.5Mbps H5 模式，若杀掉 rtk_hciattach 而不彻底断电，
     * 下次 115200 波特率握手必报 "bring up hci0 failed"。保留底层 hci0 常驻以支持进程热重启。 */
    bt_manager_deinit(g_cb);
    g_cb = NULL;
    g_adapter_on = 0;
    btmg_log_stop();

    g_shutting_down = 0;
}

void app_bt_audio_set_discoverable(bool on)
{
    if (!g_cb || !app_bt_audio_is_adapter_on()) return;
    g_running = on ? 1 : 0;
    if (on && g_target_alias[0])
        bt_manager_set_adapter_name(g_target_alias);
    bt_manager_set_scan_mode(on ? BTMG_SCAN_MODE_CONNECTABLE_DISCOVERABLE
                                : BTMG_SCAN_MODE_CONNECTABLE);
}

bool app_bt_audio_is_connected(void)
{
    return g_has_peer != 0;
}

/* Only pass numeric IDs and levels to amixer. Never interpolate a phone name. */
static int read_a2dp_levels(int *id, int *left, int *right)
{
    FILE *fp = popen("amixer -D bluealsa controls 2>/dev/null", "r");
    if (!fp) return -1;
    char line[256];
    int found = 0;
    while (fgets(line, sizeof(line), fp)) {
        if (strstr(line, "A2DP Capture Volume") && sscanf(line, "numid=%d", id) == 1)
            ++found;
    }
    if (pclose(fp) != 0 || found != 1) return -1;
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "amixer -D bluealsa cget numid=%d 2>/dev/null", *id);
    fp = popen(cmd, "r");
    if (!fp) return -1;
    int ok = 0;
    while (fgets(line, sizeof(line), fp))
        if (sscanf(line, " : values=%d,%d", left, right) == 2) ok = 1;
    return pclose(fp) == 0 && ok ? 0 : -1;
}

static int set_a2dp_levels(int id, int left, int right)
{
    char cmd[128];
    snprintf(cmd, sizeof(cmd), "amixer -q -D bluealsa cset numid=%d %d,%d", id, left, right);
    return system(cmd);
}

void app_bt_audio_set_ducked(bool active)
{
    static int saved_right, ducked_right;
    char peer[18];
    pthread_mutex_lock(&g_obs_lock);
    snprintf(peer, sizeof(peer), "%s", g_peer_addr);
    pthread_mutex_unlock(&g_obs_lock);
    if (!g_cb || !peer[0] || strcmp(peer, g_ducked_peer) != 0)
        g_ducked_vol = -1;
    if (!g_cb || !peer[0] || active == (g_ducked_vol >= 0)) return;
    int id, l, r;
    if (read_a2dp_levels(&id, &l, &r) != 0) return;
    if (active) {
        int dl = (l * 35 + 99) / 100, dr = (r * 35 + 99) / 100;
        if (set_a2dp_levels(id, dl, dr) != 0) return;
        g_saved_a2dp_vol = l;
        saved_right = r;
        g_ducked_vol = dl;
        ducked_right = dr;
        snprintf(g_ducked_peer, sizeof(g_ducked_peer), "%s", peer);
        BT_LOGI("Duck volume %d,%d -> %d,%d", l, r, dl, dr);
    } else {
        if (l == g_ducked_vol && r == ducked_right) {
            if (set_a2dp_levels(id, g_saved_a2dp_vol, saved_right) != 0) return;
            BT_LOGI("Restored volume %d,%d", g_saved_a2dp_vol, saved_right);
        }
        g_ducked_vol = -1;
    }
}

void app_bt_audio_get_peer_name(char *out, size_t len)
{
    if (!out || len == 0) return;
    pthread_mutex_lock(&g_obs_lock);
    snprintf(out, len, "%s", g_has_peer ? g_peer_name : "");
    pthread_mutex_unlock(&g_obs_lock);
}

int app_bt_audio_ctrl(app_bt_ctrl_t cmd)
{
    char peer[18] = {0};
    pthread_mutex_lock(&g_obs_lock);
    if (g_has_peer)
        snprintf(peer, sizeof(peer), "%s", g_peer_addr);
    pthread_mutex_unlock(&g_obs_lock);

    if (!g_cb || !peer[0])
        return -1;

    switch (cmd) {
    case APP_BT_CTRL_PLAY:       return bt_manager_avrcp_command(peer, BTMG_AVRCP_PLAY);
    case APP_BT_CTRL_PAUSE:      return bt_manager_avrcp_command(peer, BTMG_AVRCP_PAUSE);
    case APP_BT_CTRL_NEXT:       return bt_manager_avrcp_command(peer, BTMG_AVRCP_FORWARD);
    case APP_BT_CTRL_PREV:       return bt_manager_avrcp_command(peer, BTMG_AVRCP_BACKWARD);
    case APP_BT_CTRL_VOL_UP:     return bt_manager_avrcp_command(peer, BTMG_AVRCP_VOL_UP);
    case APP_BT_CTRL_VOL_DOWN:   return bt_manager_avrcp_command(peer, BTMG_AVRCP_VOL_DOWN);
    case APP_BT_CTRL_DISCONNECT: return bt_manager_disconnect(peer);
    default:                     return -1;
    }
}

#endif
