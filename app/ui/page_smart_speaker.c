/* LVGL speaker dashboard, 1424 x 280 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "color_conf.h"
#include "device_data.h"
#include "font_conf.h"
#include "image_conf.h"
#include "ipc.h"
#include "lvgl.h"
#include "page_conf.h"

/* ======== 全局跨页持久状态镜像（切页不丢状态、零堆分配） ======== */
static pthread_mutex_t g_ui_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    uint8_t connected;
    uint8_t discoverable;
    uint8_t streaming;
    uint8_t vol_pct;
    int32_t play_state; /* 1=播放中, 2=暂停, 0=停止 */
    int32_t pos_ms;
    int32_t len_ms;
    int32_t kws_disable_on_bt;
    char    peer_name[64];
    char    title[256];
    char    artist[128];
    char    album[128];
    char    ai_status[128];
    char    asr_text[512];
    char    llm_text[2048];
} g_state = {
    .discoverable = 1,
    .vol_pct = 75,
    .ai_status = "等待唤醒",
};

static int g_bus_started = 0;
static volatile int g_ui_dirty = 1;
static int g_page_active = 0;
static lv_timer_t *g_sync_timer = NULL;

/* ======== 页面局部 LVGL 控件指针（退出页面时全部置 NULL） ======== */
static lv_style_t com_style;
static lv_obj_t *lbl_bt_badge     = NULL;

static lv_obj_t *lbl_kws_mode     = NULL;
static lv_obj_t *btn_kws_mode     = NULL;

static lv_obj_t *lbl_track_meta   = NULL;
static lv_obj_t *lbl_track_title   = NULL;
static lv_obj_t *lbl_time_cur     = NULL;
static lv_obj_t *lbl_time_tot     = NULL;
static lv_obj_t *bar_song_prog    = NULL;
static lv_obj_t *lbl_vol_val      = NULL;
static lv_obj_t *lbl_btn_play_ico = NULL;

static lv_obj_t *ai_orb;
static lv_obj_t *player_body, *transport, *pair_button;
static lv_obj_t *dot_ai_state     = NULL;
static lv_obj_t *lbl_ai_status    = NULL;
static lv_obj_t *box_chat_scroll  = NULL;
static lv_obj_t *lbl_chat_user    = NULL;
static lv_obj_t *lbl_chat_ai      = NULL;
static lv_obj_t *lbl_bt_action    = NULL;

static void obj_font_set(lv_obj_t *obj, int type, uint16_t weight)
{
    lv_font_t *font = get_font(type, weight);
    if (font)
        lv_obj_set_style_text_font(obj, font, LV_PART_MAIN);
}

static void fmt_mmss(char *buf, size_t sz, int ms)
{
    if (ms < 0) ms = 0;
    int s = ms / 1000;
    snprintf(buf, sz, "%02d:%02d", s / 60, s % 60);
}

/* ======== 主线程安全 UI 渲染（由重入合并的 lv_async_call 驱动） ======== */
static void render_from_snapshot(void)
{
    if (!g_page_active)
        return;

    pthread_mutex_lock(&g_ui_lock);
    uint8_t pairing   = g_state.discoverable;
    uint8_t conn      = g_state.connected;
    uint8_t streaming = g_state.streaming;
    uint8_t vol_pct   = g_state.vol_pct;
    int32_t pstate    = g_state.play_state;
    int32_t pos_ms    = g_state.pos_ms;
    int32_t len_ms    = g_state.len_ms;
    int32_t kws_off   = g_state.kws_disable_on_bt;

    char peer[64], title[256], artist[128], album[128];
    char ai_st[128], asr[512], llm[2048];
    snprintf(peer,   sizeof(peer),   "%s", g_state.peer_name);
    snprintf(title,  sizeof(title),  "%s", g_state.title);
    snprintf(artist, sizeof(artist), "%s", g_state.artist);
    snprintf(album,  sizeof(album),  "%s", g_state.album);
    snprintf(ai_st,  sizeof(ai_st),  "%s", g_state.ai_status);
    snprintf(asr,    sizeof(asr),    "%s", g_state.asr_text);
    snprintf(llm,    sizeof(llm),    "%s", g_state.llm_text);
    pthread_mutex_unlock(&g_ui_lock);

    if (conn) {
        lv_label_set_text_fmt(lbl_bt_badge, "已连接   %s", peer[0] ? peer : "蓝牙音频");
        lv_obj_clear_flag(transport, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lv_obj_get_parent(lbl_bt_action), LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lbl_vol_val, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(pair_button, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(lbl_bt_badge, pairing ? "蓝牙可发现" : "蓝牙未连接");
        lv_obj_add_flag(transport, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lv_obj_get_parent(lbl_bt_action), LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lbl_vol_val, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(pair_button, LV_OBJ_FLAG_HIDDEN);
    }
    lv_label_set_text(lbl_kws_mode, kws_off ? "放歌唤醒   关" : "放歌唤醒   开");
    lv_obj_set_style_bg_color(btn_kws_mode, lv_color_hex(kws_off ? 0x424756 : 0x29534F), 0);
    lv_label_set_text(lbl_track_title, !conn ? "连接蓝牙，开始听歌" :
                      title[0] ? title : (pstate == 1 || streaming) ? "正在播放" : "音乐已暂停");
    if (!conn) lv_label_set_text(lbl_track_meta, "在手机蓝牙列表中选择  XIAOZHI_SPEAKER");
    else if (artist[0] && album[0]) lv_label_set_text_fmt(lbl_track_meta, "%s  ·  %s", artist, album);
    else lv_label_set_text(lbl_track_meta, artist[0] ? artist : album[0] ? album : "蓝牙音频");
    if (!conn) pos_ms = len_ms = 0;

    if (lbl_time_cur && lbl_time_tot && bar_song_prog) {
        char c_str[16], t_str[16];
        fmt_mmss(c_str, sizeof(c_str), pos_ms);
        fmt_mmss(t_str, sizeof(t_str), len_ms);
        lv_label_set_text(lbl_time_cur, c_str);
        lv_label_set_text(lbl_time_tot, t_str);
        int prog = (len_ms > 0) ? (int)((int64_t)pos_ms * 100 / len_ms) : 0;
        if (prog < 0) prog = 0;
        if (prog > 100) prog = 100;
        lv_bar_set_value(bar_song_prog, prog, LV_ANIM_OFF);
    }

    if (lbl_vol_val)
        lv_label_set_text_fmt(lbl_vol_val, "音量 %u%%", (unsigned)vol_pct);

    if (lbl_btn_play_ico) {
        int is_playing = (pstate == 1 || streaming != 0);
        lv_label_set_text(lbl_btn_play_ico, is_playing ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
    }

    /* Match the orb glow to the dialog status. */
    if (lbl_ai_status && dot_ai_state) {
        lv_label_set_text(lbl_ai_status, ai_st);
        lv_color_t c = lv_color_hex(0x78E6CC);
        if (strstr(ai_st, "聆听"))      c = lv_color_hex(0x22C55E);
        else if (strstr(ai_st, "追问")) c = lv_color_hex(0xF59E0B);
        else if (strstr(ai_st, "回答") || strstr(ai_st, "思考")) c = lv_color_hex(0x38BDF8);
        lv_obj_set_style_bg_color(dot_ai_state, c, 0);
        lv_obj_set_style_shadow_color(ai_orb, c, 0);
    }

    const char *question = asr[0] ? asr : "说出唤醒词";
    const char *answer = llm[0] ? llm : asr[0] ? "" : "Hello Computer";
    if (!asr[0] && streaming && kws_off) {
        question = "音乐播放中";
        answer = "放歌唤醒已关闭";
    }
    if (strcmp(lv_label_get_text(lbl_chat_user), question) ||
        strcmp(lv_label_get_text(lbl_chat_ai), answer)) {
        lv_label_set_text(lbl_chat_user, question);
        lv_label_set_text(lbl_chat_ai, answer);
        lv_obj_scroll_to_y(box_chat_scroll, LV_COORD_MAX, LV_ANIM_OFF);
    }

    if (lbl_bt_action)
        lv_label_set_text(lbl_bt_action, conn ? "断开蓝牙" : "蓝牙配对");
}

static void ui_poll_timer_cb(lv_timer_t *timer)
{
    (void)timer;
    if (!g_page_active || !g_ui_dirty)
        return;
    g_ui_dirty = 0;
    render_from_snapshot();
}

static void schedule_ui_refresh(void)
{
    /* IPC 后台线程仅置脏标志，绝不跨线程调用非线程安全的 lv_mem_alloc / lv_timer_create */
    g_ui_dirty = 1;
}

/* ======== 全局单实例 IPC 接收线程 ======== */
static void append_llm_stream(const char *part)
{
    if (!part || !part[0])
        return;
    const char *prefix = "小智：";
    size_t plen = strlen(prefix);
    const char *cur_body = (strncmp(g_state.llm_text, prefix, plen) == 0)
                           ? (g_state.llm_text + plen) : g_state.llm_text;
    size_t cur_len = strlen(cur_body);
    size_t new_len = strlen(part);

    if (cur_len > 0 && new_len >= cur_len && strncmp(part, cur_body, cur_len) == 0) {
        snprintf(g_state.llm_text, sizeof(g_state.llm_text), "小智：%s", part);
    } else if (cur_len >= new_len && strcmp(cur_body + cur_len - new_len, part) == 0) {
        return;
    } else if (cur_len == 0) {
        snprintf(g_state.llm_text, sizeof(g_state.llm_text), "小智：%s", part);
    } else {
        size_t total_len = strlen(g_state.llm_text);
        if (total_len + new_len + 1 < sizeof(g_state.llm_text))
            strcat(g_state.llm_text, part);
    }
}

static void *ui_ipc_rx_thread(void *arg)
{
    (void)arg;
    while (1) {
        xz_ipc_msg_t msg;
        if (xz_ipc_poll_recv(&msg, 500) <= 0)
            continue;

        pthread_mutex_lock(&g_ui_lock);
        switch (msg.type) {
        case IPC_BT_STATE:
            g_state.connected    = msg.connected;
            g_state.discoverable = msg.discoverable;
            g_state.streaming    = msg.streaming;
            g_state.vol_pct      = msg.vol_pct;
            g_state.play_state   = msg.arg2;
            snprintf(g_state.peer_name, sizeof(g_state.peer_name), "%s", msg.peer_name);
            /* 同步到全局 device_state 供时钟主页右上角蓝牙图标直接读取 */
            get_device_state()->ble_mesh_state = msg.connected ? CONNECT : DISCONNECT;
            break;

        case IPC_BT_TRACK:
            snprintf(g_state.title,  sizeof(g_state.title),  "%s", msg.text);
            snprintf(g_state.artist, sizeof(g_state.artist), "%s", msg.artist);
            snprintf(g_state.album,  sizeof(g_state.album),  "%s", msg.album);
            if (msg.arg2 > 0 || !g_state.connected)
                g_state.len_ms = msg.arg2;
            break;

        case IPC_BT_POS:
            g_state.pos_ms = msg.arg1;
            if (msg.arg2 > 0)
                g_state.len_ms = msg.arg2;
            break;

        case IPC_AI_TEXT:
            if (msg.seq == AI_TEXT_STATUS) {
                snprintf(g_state.ai_status, sizeof(g_state.ai_status), "%s", msg.text);
            } else if (msg.seq == AI_TEXT_ASR) {
                snprintf(g_state.asr_text, sizeof(g_state.asr_text), "你：%s", msg.text);
                g_state.llm_text[0] = '\0';
            } else if (msg.seq == AI_TEXT_LLM) {
                append_llm_stream(msg.text);
            }
            break;

        case IPC_SYS_HW_SYNC:
            if (msg.arg1 >= 0 && msg.arg1 <= 100)
                get_device_state()->volume_value = msg.arg1;
            if (msg.arg2 >= 0 && msg.arg2 <= 100)
                get_device_state()->brightness_value = msg.arg2;
            break;

        default:
            break;
        }
        pthread_mutex_unlock(&g_ui_lock);

        schedule_ui_refresh();
    }
    return NULL;
}

void ui_ipc_bus_init(void)
{
    if (g_bus_started)
        return;
    if (xz_ipc_init(XZ_EP_UI) != 0)
        return;

    pthread_t th;
    if (pthread_create(&th, NULL, ui_ipc_rx_thread, NULL) == 0) {
        pthread_detach(th);
        g_bus_started = 1;
    }
    xz_ipc_request_sync();
}

bool ui_is_media_or_ai_active(void)
{
    bool active = false;
    pthread_mutex_lock(&g_ui_lock);
    if (g_state.streaming || g_state.play_state == 1 ||
        strstr(g_state.ai_status, "聆听") != NULL ||
        strstr(g_state.ai_status, "回答") != NULL ||
        strstr(g_state.ai_status, "追问") != NULL)
    {
        active = true;
    }
    pthread_mutex_unlock(&g_ui_lock);
    return active || (g_page_active != 0);
}

/* ======== 触控交互回调 ======== */
static void reset_widget_ptrs(void)
{
    lbl_bt_badge     = NULL;

    lbl_kws_mode     = NULL;
    btn_kws_mode     = NULL;
    lbl_track_meta   = NULL;
    lbl_track_title   = NULL;
    lbl_time_cur     = NULL;
    lbl_time_tot     = NULL;
    bar_song_prog    = NULL;
    lbl_vol_val      = NULL;
    lbl_btn_play_ico = NULL;
    player_body = transport = pair_button = NULL;
    ai_orb = NULL;
    dot_ai_state     = NULL;
    lbl_ai_status    = NULL;
    box_chat_scroll  = NULL;
    lbl_chat_user    = NULL;
    lbl_chat_ai      = NULL;
    lbl_bt_action    = NULL;
}

static void on_back_clicked(lv_event_t *e)
{
    (void)e;
    g_page_active = 0;
    if (g_sync_timer) {
        lv_timer_del(g_sync_timer);
        g_sync_timer = NULL;
    }
    reset_widget_ptrs();
    delete_current_page(&com_style);
    init_page_main();
}

static void on_kws_toggle_clicked(lv_event_t *e)
{
    (void)e;
    int next_val;
    pthread_mutex_lock(&g_ui_lock);
    g_state.kws_disable_on_bt = !g_state.kws_disable_on_bt;
    next_val = g_state.kws_disable_on_bt;
    pthread_mutex_unlock(&g_ui_lock);

    xz_ipc_msg_t m;
    memset(&m, 0, sizeof(m));
    m.type = IPC_UI_KWS_MODE;
    m.arg1 = next_val;
    (void)xz_ipc_send(XZ_EP_AI, &m);

    render_from_snapshot();
}

static void on_prev_clicked(lv_event_t *e)
{
    (void)e;
    xz_ipc_send_bt_cmd(BT_CMD_PREV);
}

static void on_play_pause_clicked(lv_event_t *e)
{
    (void)e;
    pthread_mutex_lock(&g_ui_lock);
    int playing = (g_state.play_state == 1 || g_state.streaming != 0);
    pthread_mutex_unlock(&g_ui_lock);
    xz_ipc_send_bt_cmd(playing ? BT_CMD_PAUSE : BT_CMD_PLAY);
}

static void on_next_clicked(lv_event_t *e)
{
    (void)e;
    xz_ipc_send_bt_cmd(BT_CMD_NEXT);
}

static void on_bt_conn_btn_clicked(lv_event_t *e)
{
    (void)e;
    pthread_mutex_lock(&g_ui_lock);
    int conn = g_state.connected;
    pthread_mutex_unlock(&g_ui_lock);
    xz_ipc_send_bt_cmd(conn ? BT_CMD_DISCONNECT : BT_CMD_SET_DISC_ON);
}

/* ======== 页面构建 (适配 T113 1424x280 超宽屏) ======== */
static void com_style_init(void)
{
    lv_style_init(&com_style);
    if (!lv_style_is_empty(&com_style))
        lv_style_reset(&com_style);
    lv_style_set_bg_color(&com_style, lv_color_hex(0x232941));
    lv_style_set_radius(&com_style, 0);
    lv_style_set_border_width(&com_style, 0);
    lv_style_set_pad_all(&com_style, 0);
    lv_style_set_outline_width(&com_style, 0);
}

/* 1424 x 280. All artwork is drawn with LVGL primitives. */
static lv_obj_t *shape(lv_obj_t *parent, int x, int y, int w, int h, int radius, unsigned color)
{
    lv_obj_t *obj = lv_obj_create(parent);
    lv_obj_remove_style_all(obj);
    lv_obj_set_pos(obj, x, y);
    lv_obj_set_size(obj, w, h);
    lv_obj_set_style_radius(obj, radius, 0);
    lv_obj_set_style_bg_color(obj, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(obj, LV_OPA_COVER, 0);
    lv_obj_clear_flag(obj, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return obj;
}

static lv_obj_t *label(lv_obj_t *parent, int x, int y, int w, int size, unsigned color, const char *s)
{
    lv_obj_t *l = lv_label_create(parent);
    obj_font_set(l, FONT_TYPE_CN, size);
    lv_label_set_text(l, s);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_size(l, w, size + 10);
    lv_obj_set_pos(l, x, y);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    return l;
}

static lv_obj_t *control(lv_obj_t *p, int x, int y, int w, int h, unsigned bg,
                         const char *symbol, lv_event_cb_t cb)
{
    lv_obj_t *b = shape(p, x, y, w, h, h/2, bg);
    lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
    lv_obj_set_style_bg_color(b, lv_color_hex(0x546675), LV_STATE_PRESSED);
    lv_obj_t *l = lv_label_create(b);
    if (symbol) {
        lv_obj_set_style_text_font(l, &lv_font_montserrat_32, 0);
        lv_label_set_text(l, symbol);
    } else {
        obj_font_set(l, FONT_TYPE_CN, 18);
        lv_label_set_text(l, "");
    }
    lv_obj_set_style_text_color(l, lv_color_hex(bg == 0x94EBEC ? 0x11162B : 0xF5F6FA), 0);
    lv_obj_center(l);
    return l;
}

static void toggle_assistant(lv_event_t *e)
{
    lv_obj_t *panel = lv_event_get_user_data(e);
    if (lv_obj_has_flag(panel, LV_OBJ_FLAG_HIDDEN)) {
        if (lv_event_get_target(e) == lv_obj_get_parent(panel)) return;
        lv_obj_add_flag(player_body, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_update_layout(panel);
        lv_obj_scroll_to_y(box_chat_scroll, LV_COORD_MAX, LV_ANIM_OFF);
    } else {
        lv_obj_add_flag(panel, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(player_body, LV_OBJ_FLAG_HIDDEN);
    }
}

static void gradient(lv_obj_t *obj, unsigned end, lv_grad_dir_t direction)
{
    lv_obj_set_style_bg_grad_color(obj, lv_color_hex(end), 0);
    lv_obj_set_style_bg_grad_dir(obj, direction, 0);
}

static void build_player(lv_obj_t *root)
{
    gradient(root, 0x10131E, LV_GRAD_DIR_HOR);
    /* The record has a fixed centre; only the orb accepts touch. */
    for (int i = 0; i < 13; ++i) {
        int d = 250 - 12*i;
        lv_obj_t *ring = shape(root, 40+6*i, 15+6*i, d, d, LV_RADIUS_CIRCLE, 0x090B13);
        gradient(ring, 0x232638, LV_GRAD_DIR_HOR);
        lv_obj_set_style_border_width(ring, i ? 1 : 2, 0);
        lv_obj_set_style_border_color(ring, lv_color_hex(i ? 0x33374B : 0x555D76), 0);
    }
    shape(root, 349, 32, 9, 9, LV_RADIUS_CIRCLE, 0x94EBEC);
    lbl_bt_badge = label(root, 373, 22, 476, 18, 0xA6DCDD, "");
    lbl_vol_val = label(root, 1025, 22, 115, 18, 0xBCC4DB, "");
    lbl_bt_action = control(root, 1150, 12, 124, 48, 0x293049, NULL, on_bt_conn_btn_clicked);
    control(root, 1312, 11, 72, 50, 0x293049, LV_SYMBOL_HOME, on_back_clicked);

    player_body = shape(root, 325, 62, 1050, 218, 0, 0);
    lv_obj_set_style_bg_opa(player_body, LV_OPA_TRANSP, 0);
    lbl_track_title = label(player_body, 30, 0, 990, 36, 0xF4F7FF, "");
    lbl_track_meta = label(player_body, 30, 53, 990, 20, 0xBCC4DB, "");
    lv_obj_set_style_text_align(lbl_track_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(lbl_track_meta, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *pair = control(player_body, 425, 118, 200, 62, 0x94EBEC, NULL, on_bt_conn_btn_clicked);
    lv_label_set_text(pair, "蓝牙配对");
    pair_button = lv_obj_get_parent(pair);

    transport = shape(player_body, 0, 85, 1050, 133, 0, 0);
    lv_obj_set_style_bg_opa(transport, LV_OPA_TRANSP, 0);
    bar_song_prog = lv_bar_create(transport);
    lv_obj_set_pos(bar_song_prog, 107, 17);
    lv_obj_set_size(bar_song_prog, 836, 5);
    lv_obj_set_style_bg_opa(bar_song_prog, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(bar_song_prog, lv_color_hex(0x41475D), 0);
    lv_obj_set_style_bg_color(bar_song_prog, lv_color_hex(0x86E6ED), LV_PART_INDICATOR);
    lbl_time_cur = label(transport, 26, 5, 78, 18, 0xCDD6EC, "");
    lbl_time_tot = label(transport, 946, 5, 78, 18, 0xCDD6EC, "");
    lv_obj_set_style_text_align(lbl_time_tot, LV_TEXT_ALIGN_RIGHT, 0);
    control(transport, 348, 49, 84, 62, 0x293049, LV_SYMBOL_PREV, on_prev_clicked);
    lbl_btn_play_ico = control(transport, 486, 41, 78, 78, 0x94EBEC, LV_SYMBOL_PLAY, on_play_pause_clicked);
    control(transport, 618, 49, 84, 62, 0x293049, LV_SYMBOL_NEXT, on_next_clicked);
}

static void build_assistant(lv_obj_t *root)
{
    lv_obj_t *p = shape(root, 443, 68, 814, 200, 26, 0x26364A);
    gradient(p, 0x1C2236, LV_GRAD_DIR_VER);
    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_border_color(p, lv_color_hex(0x52657C), 0);
    lv_obj_add_flag(root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(root, toggle_assistant, LV_EVENT_CLICKED, p);
    label(p, 26, 16, 78, 28, 0xEEFAFF, "小智");
    dot_ai_state = shape(p, 106, 34, 10, 10, LV_RADIUS_CIRCLE, 0x94EBEC);
    lbl_ai_status = label(p, 129, 24, 290, 18, 0xADEBEE, "");
    lbl_kws_mode = control(p, 542, 14, 166, 48, 0x29534F, NULL, on_kws_toggle_clicked);
    btn_kws_mode = lv_obj_get_parent(lbl_kws_mode);
    lv_obj_t *close = control(p, 736, 12, 56, 52, 0x364459, LV_SYMBOL_CLOSE, NULL);
    lv_obj_add_event_cb(lv_obj_get_parent(close), toggle_assistant, LV_EVENT_CLICKED, p);
    shape(p, 26, 74, 762, 1, 0, 0x475870);
    box_chat_scroll = shape(p, 26, 84, 762, 104, 0, 0);
    lv_obj_set_style_bg_opa(box_chat_scroll, LV_OPA_TRANSP, 0);
    lv_obj_add_flag(box_chat_scroll, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_scroll_dir(box_chat_scroll, LV_DIR_VER);
    lv_obj_set_flex_flow(box_chat_scroll, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(box_chat_scroll, 6, 0);
    lbl_chat_user = label(box_chat_scroll, 0, 0, 750, 20, 0x9AD7CE, "");
    lbl_chat_ai = label(box_chat_scroll, 0, 0, 750, 24, 0xF2FAF9, "");
    lv_label_set_long_mode(lbl_chat_user, LV_LABEL_LONG_WRAP);
    lv_label_set_long_mode(lbl_chat_ai, LV_LABEL_LONG_WRAP);
    lv_obj_set_height(lbl_chat_user, LV_SIZE_CONTENT);
    lv_obj_set_height(lbl_chat_ai, LV_SIZE_CONTENT);

    lv_obj_t *orb = shape(root, 111, 86, 108, 108, LV_RADIUS_CIRCLE, 0xABFFF8);
    ai_orb = orb;
    gradient(orb, 0x8469FD, LV_GRAD_DIR_VER);
    lv_obj_set_style_shadow_width(orb, 34, 0);
    lv_obj_set_style_shadow_color(orb, lv_color_hex(0x60ADFF), 0);
    lv_obj_set_style_shadow_opa(orb, LV_OPA_60, 0);
    lv_obj_set_style_bg_color(orb, lv_color_hex(0xFFFFFF), LV_STATE_PRESSED);
    lv_obj_add_flag(orb, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_ADV_HITTEST);
    lv_obj_add_event_cb(orb, toggle_assistant, LV_EVENT_CLICKED, p);
    lv_obj_t *face = shape(orb, 15, 24, 78, 54, 27, 0x162449);
    gradient(face, 0x363371, LV_GRAD_DIR_VER);
    for (int i = 0; i < 2; ++i)
        shape(face, 21 + i*27, 16, 9, 22, 5, 0xABFFFA);
    shape(orb, 44, 87, 20, 4, 2, 0xE1DFFF);
    if (getenv("XZ_CHECK_ORB")) {
        lv_event_send(orb, LV_EVENT_CLICKED, NULL);
        bool opened = !lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN);
        lv_event_send(lv_obj_get_parent(close), LV_EVENT_CLICKED, NULL);
        bool closed = lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN);
        lv_event_send(orb, LV_EVENT_CLICKED, NULL);
        lv_event_send(root, LV_EVENT_CLICKED, NULL);
        printf("[UI] orb test %s\n", opened && closed &&
               lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN) ? "PASS" : "FAIL");
        lv_event_send(orb, LV_EVENT_CLICKED, NULL);
    }
}

void init_page_smart_speaker(void)
{
    ui_ipc_bus_init();
    com_style_init();

    if (g_sync_timer) {
        lv_timer_del(g_sync_timer);
        g_sync_timer = NULL;
    }
    reset_widget_ptrs();

    lv_obj_t *root = lv_obj_create(lv_scr_act());
    lv_obj_add_style(root, &com_style, 0);
    lv_obj_set_size(root, 1424, 280);
    lv_obj_set_pos(root, 0, 0);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);

    build_player(root);
    build_assistant(root);

    g_page_active = 1;
    g_ui_dirty = 0;
    render_from_snapshot();
    g_sync_timer = lv_timer_create(ui_poll_timer_cb, 50, NULL);
}
