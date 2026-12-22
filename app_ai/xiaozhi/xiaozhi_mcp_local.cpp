/**
 * @file xiaozhi_mcp_local.cpp
 * @brief 端侧 C++17 轻量级 MCP (JSON-RPC 2.0) 协议栈：完整握手 + 蓝牙播控/曲目感知/音量/背光 4 工具
 */

#include "xiaozhi_mcp_local.h"

#include "json_owner.hpp"
#include <mutex>
#include <string_view>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern "C" {
#include "xiaozhi_audio.h"

extern int  em_set_audio_vol(int vol);
extern void em_hal_brightness_set_value(int value);

}

using speaker::Json;
static std::mutex g_mcp_lock;
struct Track {
    uint8_t connected;
    uint8_t streaming;
    uint8_t playing;
    uint8_t vol_pct = 75;
    int32_t duration_ms;
    char    peer_name[64];
    char    title[sizeof(xz_ipc_msg_t::text)];
    char    artist[128];
    char    album[128];
};
static Track g_bt_shadow{};

void xiaozhi_mcp_update_bt_state(const xz_ipc_msg_t *msg)
{
    if (!msg) return;
    std::lock_guard lock(g_mcp_lock);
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
}

void xiaozhi_mcp_update_bt_track(const xz_ipc_msg_t *msg)
{
    if (!msg) return;
    std::lock_guard lock(g_mcp_lock);
    snprintf(g_bt_shadow.title,  sizeof(g_bt_shadow.title),  "%s", msg->text);
    snprintf(g_bt_shadow.artist, sizeof(g_bt_shadow.artist), "%s", msg->artist);
    snprintf(g_bt_shadow.album,  sizeof(g_bt_shadow.album),  "%s", msg->album);
    g_bt_shadow.duration_ms = msg->arg2;
}

static void send_jsonrpc_reply(xiaozhi_client_t *client, const cJSON *id,
                               cJSON *result_obj, int err_code, const char *err_msg)
{
    Json env(cJSON_CreateObject()), result(result_obj), request_id(cJSON_Duplicate(id, 1));
    if (!env || !request_id) return;
    cJSON_AddStringToObject(env.get(), "session_id", client->session_id);
    cJSON_AddStringToObject(env.get(), "type", "mcp");
    auto *rpc = cJSON_AddObjectToObject(env.get(), "payload");
    if (!rpc || !cJSON_AddItemToObject(rpc, "id", request_id.get())) return;
    request_id.release();
    cJSON_AddStringToObject(rpc, "jsonrpc", "2.0");
    if (result) {
        if (!cJSON_AddItemToObject(rpc, "result", result.get())) return;
        result.release();
    } else {
        auto *err = cJSON_AddObjectToObject(rpc, "error");
        cJSON_AddNumberToObject(err, "code", err_code ? err_code : -32603);
        cJSON_AddStringToObject(err, "message", err_msg ? err_msg : "Internal error");
    }
    const auto text = speaker::serialize(env.get());
    if (!text || xiaozhi_ws_send_text(&client->ws, text.get()) < 0)
        fprintf(stderr, "[MCP] reply enqueue failed\n");
}

static void add_tool_schema(cJSON *tools, const char *name, const char *desc,
                            const char *prop_name, const char *prop_type,
                            const char *prop_desc, int min_v, int max_v)
{
    Json item(cJSON_CreateObject());
    auto *t = item.get();
    if (!t) return;
    cJSON_AddStringToObject(t, "name", name);
    cJSON_AddStringToObject(t, "description", desc);

    auto *schema = cJSON_AddObjectToObject(t, "inputSchema");
    cJSON_AddStringToObject(schema, "type", "object");
    auto *props = cJSON_AddObjectToObject(schema, "properties");

    if (prop_name) {
        auto *p = cJSON_AddObjectToObject(props, prop_name);
        cJSON_AddStringToObject(p, "type", prop_type);
        cJSON_AddStringToObject(p, "description", prop_desc);
        if (strcmp(prop_type, "integer") == 0) {
            cJSON_AddNumberToObject(p, "minimum", min_v);
            cJSON_AddNumberToObject(p, "maximum", max_v);
        }

        auto *required = cJSON_AddArrayToObject(schema, "required");
        Json name_node(cJSON_CreateString(prop_name));
        if (cJSON_AddItemToArray(required, name_node.get())) name_node.release();
    }
    if (cJSON_AddItemToArray(tools, t)) item.release();
}

static cJSON *make_tool_text_result(const char *text, bool is_error)
{
    Json result(cJSON_CreateObject()), item(cJSON_CreateObject());
    auto *content = cJSON_AddArrayToObject(result.get(), "content");
    if (!content || !item ||
        !cJSON_AddStringToObject(item.get(), "type", "text") ||
        !cJSON_AddStringToObject(item.get(), "text", text ? text : "") ||
        !cJSON_AddItemToArray(content, item.get())) return nullptr;
    item.release();
    cJSON_AddBoolToObject(result.get(), "isError", is_error);
    return result.release();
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
        Track track;
        {
            std::lock_guard lock(g_mcp_lock);
            track = g_bt_shadow;
        }
        Json info(cJSON_CreateObject());
        cJSON_AddBoolToObject(info.get(), "connected", track.connected);
        cJSON_AddStringToObject(info.get(), "peer_device", track.peer_name);
        cJSON_AddBoolToObject(info.get(), "playing", track.playing);
        cJSON_AddStringToObject(info.get(), "title", track.title);
        cJSON_AddStringToObject(info.get(), "artist", track.artist);
        cJSON_AddStringToObject(info.get(), "album", track.album);
        cJSON_AddNumberToObject(info.get(), "bt_volume", track.vol_pct);
        cJSON_AddNumberToObject(info.get(), "duration_sec", track.duration_ms / 1000);
        const auto text = speaker::serialize(info.get());
        return make_tool_text_result(text ? text.get() : "读取蓝牙状态失败", !text);
    }

    if (strcmp(tool_name, "bt_music_control") == 0) {
        const cJSON *act_item = args ? cJSON_GetObjectItemCaseSensitive(args, "action") : NULL;
        const char *act = (act_item && cJSON_IsString(act_item)) ? act_item->valuestring : "";

        struct Action {
            std::string_view name;
            xz_bt_cmd_t command;
            xz_focus_policy_t policy;
            const char *reply;
        };
        static constexpr Action actions[] = {
            {"play", BT_CMD_PLAY, FOCUS_FORCE_PLAY, "已发送播放指令"},
            {"pause", BT_CMD_PAUSE, FOCUS_STAY_PAUSED, "已发送暂停指令"},
            {"next", BT_CMD_NEXT, FOCUS_FORCE_PLAY, "已发送下一首指令"},
            {"prev", BT_CMD_PREV, FOCUS_FORCE_PLAY, "已发送上一首指令"},
            {"disconnect", BT_CMD_DISCONNECT, FOCUS_STAY_PAUSED, "已发送断开蓝牙指令"},
        };
        for (const auto &action : actions) {
            if (action.name != act) continue;
            xz_ipc_msg_t command{};
            command.type = IPC_BT_CMD;
            command.arg1 = action.command;
            if (xz_ipc_send(XZ_EP_BT, &command) != 1)
                return make_tool_text_result("蓝牙指令发送失败，请稍后重试", true);
            xiaozhi_audio_set_focus_policy(action.policy);
            return make_tool_text_result(action.reply, false);
        }
        return make_tool_text_result("不支持的 action 参数，可选: play/pause/next/prev/disconnect", true);
    }

    if (strcmp(tool_name, "speaker_set_volume") == 0) {
        const cJSON *v = args ? cJSON_GetObjectItemCaseSensitive(args, "volume") : NULL;
        if (!cJSON_IsNumber(v) || v->valuedouble != v->valueint ||
            v->valueint < 0 || v->valueint > 100)
            return make_tool_text_result("缺少有效整数参数 volume (0~100)", true);
        const int vol = v->valueint;
        em_set_audio_vol(vol);
        notify_hw_sync(vol, -1);
        char msg[64];
        snprintf(msg, sizeof(msg), "音箱音量已设为 %d%%", vol);
        return make_tool_text_result(msg, false);
    }

    if (strcmp(tool_name, "screen_set_brightness") == 0) {
        const cJSON *b = args ? cJSON_GetObjectItemCaseSensitive(args, "brightness") : NULL;
        if (!cJSON_IsNumber(b) || b->valuedouble != b->valueint ||
            b->valueint < 5 || b->valueint > 100)
            return make_tool_text_result("缺少有效整数参数 brightness (5~100)", true);
        const int bri = b->valueint;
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

    const cJSON *payload = cJSON_GetObjectItemCaseSensitive(json, "payload");
    if (!payload || !cJSON_IsObject(payload)) return;

    const cJSON *method_item = cJSON_GetObjectItemCaseSensitive(payload, "method");
    const char *method = (method_item && cJSON_IsString(method_item)) ? method_item->valuestring : "";
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(payload, "id");

    /* 安全硬底线：无 id 的 JSON-RPC Notification (如 notifications/initialized) 严禁回包 */
    if (!id || cJSON_IsNull(id)) {
        printf("[MCP] Notification received: %s\n", method);
        return;
    }

    if (!cJSON_IsString(id) && !cJSON_IsNumber(id)) return;
    const auto *version = cJSON_GetObjectItemCaseSensitive(payload, "jsonrpc");
    if ((version && (!cJSON_IsString(version) || strcmp(version->valuestring, "2.0"))) ||
        !cJSON_IsString(method_item)) {
        send_jsonrpc_reply(client, id, nullptr, -32600, "Invalid Request");
        return;
    }
    printf("[MCP] <<< Request method=%s\n", method);

    if (strcmp(method, "initialize") == 0) {
        cJSON *res = cJSON_CreateObject();
        cJSON_AddStringToObject(res, "protocolVersion", "2024-11-05");
        auto *caps = cJSON_AddObjectToObject(res, "capabilities");
        cJSON_AddObjectToObject(caps, "tools");
        auto *srv = cJSON_AddObjectToObject(res, "serverInfo");
        cJSON_AddStringToObject(srv, "name", "xiaozhi-t113-bt-speaker");
        cJSON_AddStringToObject(srv, "version", "1.0.0");
        send_jsonrpc_reply(client, id, res, 0, NULL);
        return;
    }

    if (strcmp(method, "tools/list") == 0) {
        cJSON *res = cJSON_CreateObject();
        auto *tools = cJSON_AddArrayToObject(res, "tools");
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
        send_jsonrpc_reply(client, id, res, 0, NULL);
        return;
    }

    if (strcmp(method, "tools/call") == 0) {
        const cJSON *params = cJSON_GetObjectItemCaseSensitive(payload, "params");
        const cJSON *tname  = params ? cJSON_GetObjectItemCaseSensitive(params, "name") : NULL;
        const cJSON *targs  = params ? cJSON_GetObjectItemCaseSensitive(params, "arguments") : NULL;
        if (!cJSON_IsObject(params) || !cJSON_IsString(tname) || (targs && !cJSON_IsObject(targs))) {
            send_jsonrpc_reply(client, id, NULL, -32602, "Invalid tool parameters");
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
