/**
 * @file xiaozhi_mcp_local.c
 * @brief 端侧纯 C 轻量级 MCP (JSON-RPC 2.0) 协议栈：完整握手 + 蓝牙播控/曲目感知/音量/背光 4 工具
 */

#include "xiaozhi_mcp_local.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xiaozhi_audio.h"

extern int  em_set_audio_vol(int vol);
extern void em_hal_brightness_set_value(int value);

static pthread_mutex_t g_mcp_lock = PTHREAD_MUTEX_INITIALIZER;
static struct {
    uint8_t connected;
    uint8_t streaming;
    uint8_t playing;
    uint8_t vol_pct;
    int32_t duration_ms;
    char    peer_name[64];
    char    title[256];
    char    artist[128];
    char    album[128];
} g_bt_shadow = { .vol_pct = 75 };

void xiaozhi_mcp_update_bt_state(const xz_ipc_msg_t *msg)
{
    if (!msg) return;
    pthread_mutex_lock(&g_mcp_lock);
    g_bt_shadow.connected = msg->connected;
    g_bt_shadow.streaming = msg->streaming;
    g_bt_shadow.playing   = (msg->arg2 == 1 || msg->streaming != 0) ? 1 : 0;
    g_bt_shadow.vol_pct   = msg->vol_pct;
    snprintf(g_bt_shadow.peer_name, sizeof(g_bt_shadow.peer_name), "%s", msg->peer_name);
    if (!msg->connected) {
        g_bt_shadow.title[0]  = '\0';
        g_bt_shadow.artist[0] = '\0';
        g_bt_shadow.album[0]  = '\0';
        g_bt_shadow.duration_ms = 0;
    }
    pthread_mutex_unlock(&g_mcp_lock);
}

void xiaozhi_mcp_update_bt_track(const xz_ipc_msg_t *msg)
{
    if (!msg) return;
    pthread_mutex_lock(&g_mcp_lock);
    snprintf(g_bt_shadow.title,  sizeof(g_bt_shadow.title),  "%s", msg->text);
    snprintf(g_bt_shadow.artist, sizeof(g_bt_shadow.artist), "%s", msg->artist);
    snprintf(g_bt_shadow.album,  sizeof(g_bt_shadow.album),  "%s", msg->album);
    g_bt_shadow.duration_ms = msg->arg2;
    pthread_mutex_unlock(&g_mcp_lock);
}

static void send_jsonrpc_reply(xiaozhi_client_t *client, const cJSON *id,
                               cJSON *result_obj, int err_code, const char *err_msg)
{
    cJSON *env = cJSON_CreateObject();
    cJSON_AddStringToObject(env, "session_id", client->session_id);
    cJSON_AddStringToObject(env, "type", "mcp");

    cJSON *rpc = cJSON_CreateObject();
    cJSON_AddStringToObject(rpc, "jsonrpc", "2.0");
    cJSON_AddItemToObject(rpc, "id", cJSON_Duplicate(id, 1));

    if (result_obj) {
        cJSON_AddItemToObject(rpc, "result", result_obj);
    } else {
        cJSON *err = cJSON_CreateObject();
        cJSON_AddNumberToObject(err, "code", err_code);
        cJSON_AddStringToObject(err, "message", err_msg ? err_msg : "error");
        cJSON_AddItemToObject(rpc, "error", err);
    }
    cJSON_AddItemToObject(env, "payload", rpc);

    char *s = cJSON_PrintUnformatted(env);
    cJSON_Delete(env);
    if (s) {
        printf("[MCP] >>> Reply: %s\n", s);
        (void)xiaozhi_ws_send_text(&client->ws, s);
        cJSON_free(s);
    }
}

static void add_tool_schema(cJSON *tools, const char *name, const char *desc,
                            const char *prop_name, const char *prop_type,
                            const char *prop_desc, int min_v, int max_v)
{
    cJSON *t = cJSON_CreateObject();
    cJSON_AddStringToObject(t, "name", name);
    cJSON_AddStringToObject(t, "description", desc);

    cJSON *schema = cJSON_CreateObject();
    cJSON_AddStringToObject(schema, "type", "object");
    cJSON *props = cJSON_CreateObject();

    if (prop_name) {
        cJSON *p = cJSON_CreateObject();
        cJSON_AddStringToObject(p, "type", prop_type);
        cJSON_AddStringToObject(p, "description", prop_desc);
        if (strcmp(prop_type, "integer") == 0) {
            cJSON_AddNumberToObject(p, "minimum", min_v);
            cJSON_AddNumberToObject(p, "maximum", max_v);
        }
        cJSON_AddItemToObject(props, prop_name, p);

        cJSON *req = cJSON_CreateArray();
        cJSON_AddItemToArray(req, cJSON_CreateString(prop_name));
        cJSON_AddItemToObject(schema, "required", req);
    }

    cJSON_AddItemToObject(schema, "properties", props);
    cJSON_AddItemToObject(t, "inputSchema", schema);
    cJSON_AddItemToArray(tools, t);
}

static cJSON *make_tool_text_result(const char *text, bool is_error)
{
    cJSON *res = cJSON_CreateObject();
    cJSON *content = cJSON_CreateArray();
    cJSON *item = cJSON_CreateObject();
    cJSON_AddStringToObject(item, "type", "text");
    cJSON_AddStringToObject(item, "text", text ? text : "");
    cJSON_AddItemToArray(content, item);
    cJSON_AddItemToObject(res, "content", content);
    cJSON_AddBoolToObject(res, "isError", is_error);
    return res;
}

static void notify_hw_sync(int vol_pct, int bri_pct)
{
    xz_ipc_msg_t m;
    memset(&m, 0, sizeof(m));
    m.type = IPC_SYS_HW_SYNC;
    m.arg1 = vol_pct;
    m.arg2 = bri_pct;
    (void)xz_ipc_send(XZ_EP_UI, &m);
}

static cJSON *handle_tool_call(const char *tool_name, const cJSON *args)
{
    if (strcmp(tool_name, "bt_get_now_playing") == 0) {
        cJSON *info = cJSON_CreateObject();
        pthread_mutex_lock(&g_mcp_lock);
        cJSON_AddBoolToObject(info,   "connected",    g_bt_shadow.connected != 0);
        cJSON_AddStringToObject(info, "peer_device",  g_bt_shadow.peer_name);
        cJSON_AddBoolToObject(info,   "playing",      g_bt_shadow.playing != 0);
        cJSON_AddStringToObject(info, "title",        g_bt_shadow.title);
        cJSON_AddStringToObject(info, "artist",       g_bt_shadow.artist);
        cJSON_AddStringToObject(info, "album",        g_bt_shadow.album);
        cJSON_AddNumberToObject(info, "bt_volume",    g_bt_shadow.vol_pct);
        cJSON_AddNumberToObject(info, "duration_sec", g_bt_shadow.duration_ms / 1000);
        pthread_mutex_unlock(&g_mcp_lock);

        char *s = cJSON_PrintUnformatted(info);
        cJSON_Delete(info);
        cJSON *res = make_tool_text_result(s ? s : "{}", false);
        if (s) cJSON_free(s);
        return res;
    }

    if (strcmp(tool_name, "bt_music_control") == 0) {
        const cJSON *act_item = args ? cJSON_GetObjectItem(args, "action") : NULL;
        const char *act = (act_item && cJSON_IsString(act_item)) ? act_item->valuestring : "";

        /* 播放/上下曲延迟到本轮 AI TTS 播报完毕后再下发，避免新歌提前响起与 AI 回答重叠混音 */
        if (strcmp(act, "play") == 0) {
            xiaozhi_audio_set_deferred_bt_cmd(BT_CMD_PLAY);
            xiaozhi_audio_set_focus_policy(FOCUS_FORCE_PLAY);
            return make_tool_text_result("将在语音回复结束后立即为您恢复蓝牙音乐播放", false);
        }
        if (strcmp(act, "pause") == 0) {
            xz_ipc_send_bt_cmd(BT_CMD_PAUSE);
            xiaozhi_audio_set_deferred_bt_cmd(0);
            xiaozhi_audio_set_focus_policy(FOCUS_STAY_PAUSED);
            return make_tool_text_result("已暂停蓝牙音乐播放", false);
        }
        if (strcmp(act, "next") == 0) {
            xiaozhi_audio_set_deferred_bt_cmd(BT_CMD_NEXT);
            xiaozhi_audio_set_focus_policy(FOCUS_FORCE_PLAY);
            return make_tool_text_result("将在语音回复结束后立即切换到下一首歌曲", false);
        }
        if (strcmp(act, "prev") == 0) {
            xiaozhi_audio_set_deferred_bt_cmd(BT_CMD_PREV);
            xiaozhi_audio_set_focus_policy(FOCUS_FORCE_PLAY);
            return make_tool_text_result("将在语音回复结束后立即切换到上一首歌曲", false);
        }
        if (strcmp(act, "disconnect") == 0) {
            xz_ipc_send_bt_cmd(BT_CMD_DISCONNECT);
            xiaozhi_audio_set_focus_policy(FOCUS_STAY_PAUSED);
            return make_tool_text_result("已断开当前手机蓝牙连接", false);
        }
        return make_tool_text_result("不支持的 action 参数，可选: play/pause/next/prev/disconnect", true);
    }

    if (strcmp(tool_name, "speaker_set_volume") == 0) {
        const cJSON *v = args ? cJSON_GetObjectItem(args, "volume") : NULL;
        if (!v || !cJSON_IsNumber(v))
            return make_tool_text_result("缺少有效整数参数 volume (0~100)", true);
        int vol = v->valueint < 0 ? 0 : (v->valueint > 100 ? 100 : v->valueint);
        em_set_audio_vol(vol);
        notify_hw_sync(vol, -1);
        char msg[64];
        snprintf(msg, sizeof(msg), "音箱音量已设为 %d%%", vol);
        return make_tool_text_result(msg, false);
    }

    if (strcmp(tool_name, "screen_set_brightness") == 0) {
        const cJSON *b = args ? cJSON_GetObjectItem(args, "brightness") : NULL;
        if (!b || !cJSON_IsNumber(b))
            return make_tool_text_result("缺少有效整数参数 brightness (5~100)", true);
        int bri = b->valueint < 5 ? 5 : (b->valueint > 100 ? 100 : b->valueint);
        em_hal_brightness_set_value(bri);
        notify_hw_sync(-1, bri);
        char msg[64];
        snprintf(msg, sizeof(msg), "屏幕亮度已设为 %d%%", bri);
        return make_tool_text_result(msg, false);
    }

    return make_tool_text_result("未知的端侧工具名称", true);
}

void xiaozhi_mcp_handle_message(xiaozhi_client_t *client, cJSON *json)
{
    if (!client || !json) return;

    const cJSON *payload = cJSON_GetObjectItem(json, "payload");
    if (!payload || !cJSON_IsObject(payload)) return;

    const cJSON *method_item = cJSON_GetObjectItem(payload, "method");
    const char *method = (method_item && cJSON_IsString(method_item)) ? method_item->valuestring : "";
    const cJSON *id = cJSON_GetObjectItem(payload, "id");

    /* 安全硬底线：无 id 的 JSON-RPC Notification (如 notifications/initialized) 严禁回包 */
    if (!id || cJSON_IsNull(id)) {
        printf("[MCP] Notification received: %s\n", method);
        return;
    }

    printf("[MCP] <<< Request method=%s\n", method);

    if (strcmp(method, "initialize") == 0) {
        cJSON *res = cJSON_CreateObject();
        cJSON_AddStringToObject(res, "protocolVersion", "2024-11-05");
        cJSON *caps = cJSON_CreateObject();
        cJSON_AddItemToObject(caps, "tools", cJSON_CreateObject());
        cJSON_AddItemToObject(res, "capabilities", caps);
        cJSON *srv = cJSON_CreateObject();
        cJSON_AddStringToObject(srv, "name", "xiaozhi-t113-bt-speaker");
        cJSON_AddStringToObject(srv, "version", "1.0.0");
        cJSON_AddItemToObject(res, "serverInfo", srv);
        send_jsonrpc_reply(client, id, res, 0, NULL);
        return;
    }

    if (strcmp(method, "tools/list") == 0) {
        cJSON *res = cJSON_CreateObject();
        cJSON *tools = cJSON_CreateArray();
        add_tool_schema(tools, "bt_get_now_playing",
                        "查询当前蓝牙连接手机、正在播放的歌曲/歌手/专辑及实时歌词(车载歌词开启时 title 为当前歌词句，artist 为歌名与歌手)",
                        NULL, NULL, NULL, 0, 0);
        add_tool_schema(tools, "bt_music_control",
                        "控制手机蓝牙音乐播放状态：播放、暂停、下一首、上一首或断开蓝牙",
                        "action", "string", "控制动作，取值之一: play, pause, next, prev, disconnect", 0, 0);
        add_tool_schema(tools, "speaker_set_volume",
                        "设置智能音箱扬声器主音量百分比 (0~100)",
                        "volume", "integer", "目标音量百分比 0~100", 0, 100);
        add_tool_schema(tools, "screen_set_brightness",
                        "设置音箱屏幕背光亮度百分比 (5~100)",
                        "brightness", "integer", "目标亮度百分比 5~100", 5, 100);
        cJSON_AddItemToObject(res, "tools", tools);
        send_jsonrpc_reply(client, id, res, 0, NULL);
        return;
    }

    if (strcmp(method, "tools/call") == 0) {
        const cJSON *params = cJSON_GetObjectItem(payload, "params");
        const cJSON *tname  = params ? cJSON_GetObjectItem(params, "name") : NULL;
        const cJSON *targs  = params ? cJSON_GetObjectItem(params, "arguments") : NULL;
        if (!tname || !cJSON_IsString(tname)) {
            send_jsonrpc_reply(client, id, NULL, -32602, "Invalid tool name");
            return;
        }
        cJSON *res = handle_tool_call(tname->valuestring, targs);
        send_jsonrpc_reply(client, id, res, 0, NULL);
        return;
    }

    if (strcmp(method, "ping") == 0) {
        send_jsonrpc_reply(client, id, cJSON_CreateObject(), 0, NULL);
        return;
    }

    send_jsonrpc_reply(client, id, NULL, -32601, "Method not found");
}
