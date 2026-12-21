/* LVGL speaker dashboard, 1424 x 280 */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern "C" {
#include "device_data.h"
#include "font_conf.h"
#include "image_conf.h"
#include "ipc.h"
#include "lvgl.h"
#include "page_conf.h"
}

#include "speaker_state.hpp"

// Owned by the LVGL thread. The IPC timer stays alive across page switches.
static SpeakerState g_state;
static int g_page_active = 0;
static lv_timer_t *ipc_timer = nullptr;

/* ======== 页面局部 LVGL 控件指针（退出页面时全部置 nullptr） ======== */
static lv_style_t com_style;
static lv_obj_t *lbl_bt_badge     = nullptr;

static lv_obj_t *lbl_kws_mode     = nullptr;
static lv_obj_t *btn_kws_mode     = nullptr;

static lv_obj_t *lbl_track_meta   = nullptr;
static lv_obj_t *lbl_track_title   = nullptr;
static lv_obj_t *lbl_time_cur     = nullptr;
static lv_obj_t *lbl_time_tot     = nullptr;
static lv_obj_t *bar_song_prog    = nullptr;
static lv_obj_t *lbl_vol_val      = nullptr;
static lv_obj_t *lbl_btn_play_ico = nullptr;

static lv_obj_t *ai_orb;
static lv_obj_t *player_body, *transport, *pair_button;
static lv_obj_t *dot_ai_state     = nullptr;
static lv_obj_t *lbl_ai_status    = nullptr;
static lv_obj_t *box_chat_scroll  = nullptr;
static lv_obj_t *lbl_chat_user    = nullptr;
static lv_obj_t *lbl_chat_ai      = nullptr;
static lv_obj_t *lbl_bt_action    = nullptr;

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

static void render_from_snapshot()
{
    if (!g_page_active) return;
    const auto &s = g_state;
    const bool conn = s.connected;
    const auto &peer = s.peer_name;
    const auto &title = s.title;
    const auto &artist = s.artist;
    const auto &album = s.album;
    const auto &ai_st = s.ai_status;
    const auto &asr = s.asr_text;
    const auto &llm = s.llm_text;
    const bool kws_off = s.kws_disable_on_bt;
    const int pos_ms = conn ? s.pos_ms : 0;
    const int len_ms = conn ? s.len_ms : 0;

    if (conn) {
        lv_label_set_text_fmt(lbl_bt_badge, "已连接   %s", peer[0] ? peer : "蓝牙音频");
        lv_obj_clear_flag(transport, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lv_obj_get_parent(lbl_bt_action), LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(lbl_vol_val, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(pair_button, LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_label_set_text(lbl_bt_badge, s.discoverable ? "蓝牙可发现" : "蓝牙未连接");
        lv_obj_add_flag(transport, LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lv_obj_get_parent(lbl_bt_action), LV_OBJ_FLAG_HIDDEN);
        lv_obj_add_flag(lbl_vol_val, LV_OBJ_FLAG_HIDDEN);
        lv_obj_clear_flag(pair_button, LV_OBJ_FLAG_HIDDEN);
    }
    lv_label_set_text(lbl_kws_mode, kws_off ? "放歌唤醒   关" : "放歌唤醒   开");
    lv_obj_set_style_bg_color(btn_kws_mode, lv_color_hex(kws_off ? 0x424756 : 0x29534F), 0);
    lv_label_set_text(lbl_track_title, !conn ? "连接蓝牙，开始听歌" :
                      title[0] ? title : s.playing() ? "正在播放" : "音乐已暂停");
    if (!conn) lv_label_set_text(lbl_track_meta, "在手机蓝牙列表中选择  XIAOZHI_SPEAKER");
    else if (artist[0] && album[0]) lv_label_set_text_fmt(lbl_track_meta, "%s  ·  %s", artist, album);
    else lv_label_set_text(lbl_track_meta, artist[0] ? artist : album[0] ? album : "蓝牙音频");


    if (lbl_time_cur && lbl_time_tot && bar_song_prog) {
        char c_str[16], t_str[16];
        fmt_mmss(c_str, sizeof(c_str), pos_ms);
        fmt_mmss(t_str, sizeof(t_str), len_ms);
        lv_label_set_text(lbl_time_cur, c_str);
        lv_label_set_text(lbl_time_tot, t_str);
        lv_bar_set_value(bar_song_prog, s.progress(), LV_ANIM_OFF);
    }

    if (lbl_vol_val)
        lv_label_set_text_fmt(lbl_vol_val, "音量 %u%%", static_cast<unsigned>(s.vol_pct));

    if (lbl_btn_play_ico) {
        lv_label_set_text(lbl_btn_play_ico, s.playing() ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY);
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
    if (!asr[0] && s.streaming && kws_off) {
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

static void ui_poll_timer_cb(lv_timer_t *)
{
    // Bound work per tick so a burst of position events cannot starve touch.
    xz_ipc_msg_t msg{};
    bool changed = false;
    for (int i = 0; i < 16 && xz_ipc_recv(&msg) == 1; ++i) {
        if (msg.type == IPC_SYS_HW_SYNC) {
            if (msg.arg1 >= 0 && msg.arg1 <= 100)
                get_device_state()->volume_value = msg.arg1;
            if (msg.arg2 >= 0 && msg.arg2 <= 100)
                get_device_state()->brightness_value = msg.arg2;
            continue;
        }
        if (msg.type == IPC_BT_STATE)
            get_device_state()->ble_mesh_state = msg.connected ? CONNECT : DISCONNECT;
        if (g_state.apply(msg)) changed = true;
    }
    if (changed) render_from_snapshot();
}

void ui_ipc_bus_init(void)
{
    if (ipc_timer || xz_ipc_init(XZ_EP_UI) != 0) return;
    ipc_timer = lv_timer_create(ui_poll_timer_cb, 20, nullptr);
    if (!ipc_timer) {
        xz_ipc_destroy();
        return;
    }
    xz_ipc_request_sync();
}

bool ui_is_media_or_ai_active(void)
{
    return g_page_active || g_state.active();
}

/* ======== 触控交互回调 ======== */
static void reset_widget_ptrs(void)
{
    lbl_bt_badge     = nullptr;

    lbl_kws_mode     = nullptr;
    btn_kws_mode     = nullptr;
    lbl_track_meta   = nullptr;
    lbl_track_title   = nullptr;
    lbl_time_cur     = nullptr;
    lbl_time_tot     = nullptr;
    bar_song_prog    = nullptr;
    lbl_vol_val      = nullptr;
    lbl_btn_play_ico = nullptr;
    player_body = transport = pair_button = nullptr;
    ai_orb = nullptr;
    dot_ai_state     = nullptr;
    lbl_ai_status    = nullptr;
    box_chat_scroll  = nullptr;
    lbl_chat_user    = nullptr;
    lbl_chat_ai      = nullptr;
    lbl_bt_action    = nullptr;
}

static void on_back_clicked(lv_event_t *e)
{
    (void)e;
    g_page_active = 0;
    reset_widget_ptrs();
    delete_current_page(&com_style);
    init_page_main();
}

static void on_kws_toggle_clicked(lv_event_t *e)
{
    (void)e;
    xz_ipc_msg_t m{};
    m.type = IPC_UI_KWS_MODE;
    m.arg1 = !g_state.kws_disable_on_bt;
    if (xz_ipc_send(XZ_EP_AI, &m) != 1) return;
    g_state.kws_disable_on_bt = m.arg1;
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
    xz_ipc_send_bt_cmd(g_state.playing() ? BT_CMD_PAUSE : BT_CMD_PLAY);
}

static void on_next_clicked(lv_event_t *e)
{
    (void)e;
    xz_ipc_send_bt_cmd(BT_CMD_NEXT);
}

static void on_bt_conn_btn_clicked(lv_event_t *e)
{
    (void)e;
    xz_ipc_send_bt_cmd(g_state.connected ? BT_CMD_DISCONNECT : BT_CMD_SET_DISC_ON);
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
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, nullptr);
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
    auto *panel = static_cast<lv_obj_t *>(lv_event_get_user_data(e));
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
    lbl_bt_action = control(root, 1150, 12, 124, 48, 0x293049, nullptr, on_bt_conn_btn_clicked);
    control(root, 1312, 11, 72, 50, 0x293049, LV_SYMBOL_HOME, on_back_clicked);

    player_body = shape(root, 325, 62, 1050, 218, 0, 0);
    lv_obj_set_style_bg_opa(player_body, LV_OPA_TRANSP, 0);
    lbl_track_title = label(player_body, 30, 0, 990, 36, 0xF4F7FF, "");
    lbl_track_meta = label(player_body, 30, 53, 990, 20, 0xBCC4DB, "");
    lv_obj_set_style_text_align(lbl_track_title, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_text_align(lbl_track_meta, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t *pair = control(player_body, 425, 118, 200, 62, 0x94EBEC, nullptr, on_bt_conn_btn_clicked);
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
    lbl_kws_mode = control(p, 542, 14, 166, 48, 0x29534F, nullptr, on_kws_toggle_clicked);
    btn_kws_mode = lv_obj_get_parent(lbl_kws_mode);
    lv_obj_t *close = control(p, 736, 12, 56, 52, 0x364459, LV_SYMBOL_CLOSE, nullptr);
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
        lv_event_send(orb, LV_EVENT_CLICKED, nullptr);
        bool opened = !lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN);
        lv_event_send(lv_obj_get_parent(close), LV_EVENT_CLICKED, nullptr);
        bool closed = lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN);
        lv_event_send(orb, LV_EVENT_CLICKED, nullptr);
        lv_event_send(root, LV_EVENT_CLICKED, nullptr);
        printf("[UI] orb test %s\n", opened && closed &&
               lv_obj_has_flag(p, LV_OBJ_FLAG_HIDDEN) ? "PASS" : "FAIL");
        lv_event_send(orb, LV_EVENT_CLICKED, nullptr);
    }
}

void init_page_smart_speaker(void)
{
    ui_ipc_bus_init();
    com_style_init();

    reset_widget_ptrs();

    lv_obj_t *root = lv_obj_create(lv_scr_act());
    lv_obj_add_style(root, &com_style, 0);
    lv_obj_set_size(root, 1424, 280);
    lv_obj_set_pos(root, 0, 0);
    lv_obj_clear_flag(root, LV_OBJ_FLAG_SCROLLABLE);

    build_player(root);
    build_assistant(root);

    g_page_active = 1;
    render_from_snapshot();
}
