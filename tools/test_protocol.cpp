// Linux host (with libcjson-dev): g++ -std=c++17 -pthread -Iapp_ai/xiaozhi -Icomponent/ipc -Iplatform/t113/include -Iplatform/t113/include/cJSON tools/test_protocol.cpp app_ai/xiaozhi/xiaozhi_{message,mcp_local}.cpp -lcjson -o /tmp/test_protocol
// Link the production message and MCP sources with cJSON. No hardware or cloud.
#include "json_owner.hpp"
#include "xiaozhi_ws.h"
extern "C" {
#include "xiaozhi_message.h"
#include "xiaozhi_audio.h"
}
#include "xiaozhi_mcp_local.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>

static xiaozhi_client_t client{};
xiaozhi_client_t *g_client_instance = &client;
static std::string reply;
static int volume = -1, brightness = -1, command, policy = -1, delivered = 1;
static int transcripts, starts, stops;
static ws_state_t state = WS_STATE_HELLO_SENT;

extern "C" {
void xiaozhi_on_ws_ready(xiaozhi_client_t *) {}
ws_state_t xiaozhi_ws_state(const xiaozhi_ws_t *) { return state; }
void xiaozhi_ws_ready(xiaozhi_ws_t *) { state = WS_STATE_READY; }
int xiaozhi_ws_send_text(xiaozhi_ws_t *, const char *s) { reply = s; return reply.size(); }
int xiaozhi_iot_handle_command(xiaozhi_iot_t *, cJSON *) { return 0; }
void xiaozhi_audio_abort_and_release_focus(xiaozhi_client_t *, const char *) {}
int xiaozhi_audio_is_speaking() { return starts > stops; }
int xiaozhi_audio_mark_tts_start(int) { ++starts; return 1; }
void xiaozhi_audio_notify_tts_eof(xiaozhi_client_t *) { ++stops; }
void xiaozhi_audio_on_cloud_stt(xiaozhi_client_t *) { ++transcripts; }
void xiaozhi_audio_set_focus_policy(int value) { policy = value; }
int em_set_audio_vol(int value) { volume = value; return 0; }
void em_hal_brightness_set_value(int value) { brightness = value; }
int xz_ipc_send(xz_ep_t ep, const xz_ipc_msg_t *msg) {
    if (ep == XZ_EP_BT) command = msg->arg1;
    return delivered;
}
}

static void dispatch(const std::string &s) {
    reply.clear();
    xiaozhi_dispatch_message(&client, s.data(), s.size());
}
static void request(const std::string &method, const std::string &params = "{}") {
    dispatch(R"({"type":"mcp","payload":{"jsonrpc":"2.0","id":"abc","method":")"
             + method + R"(","params":)" + params + "}}");
    speaker::Json json(cJSON_Parse(reply.c_str()));
    assert(json);
    auto *rpc = cJSON_GetObjectItem(json.get(), "payload");
    auto *id = cJSON_GetObjectItem(rpc, "id");
    assert(cJSON_IsString(id) && !strcmp(id->valuestring, "abc"));
}
static void call(const std::string &name, const std::string &args, bool error) {
    request("tools/call", R"({"name":")" + name + R"(","arguments":)" + args + "}");
    assert(reply.find(error ? "\"isError\":true" : "\"isError\":false") != std::string::npos);
}
int main() {
    xiaozhi_message_init();
    std::thread reader([] {
        for (int i = 0; i < 10000; ++i) {
            char sid[sizeof(client.session_id)];
            xiaozhi_copy_session(&client, sid, sizeof(sid));
            assert(!*sid || !strcmp(sid, "session-123456789") || !strcmp(sid, "live"));
            (void)xiaozhi_get_state(&client);
        }
    });
    for (int i = 0; i < 1000; ++i) {
        state = WS_STATE_HELLO_SENT;
        xiaozhi_on_ws_state(WS_STATE_CONNECTED);
        dispatch(R"({"type":"hello","session_id":"session-123456789"})");
        xiaozhi_set_state(&client, XIAOZHI_STATE_WS_CONNECTED);
    }
    reader.join();
    state = WS_STATE_HELLO_SENT;
    dispatch(R"({"type":"hello","session_id":"live"})");
    assert(state == WS_STATE_READY && !strcmp(client.session_id, "live"));
    dispatch(R"({"type":"stt","text":"hi","session_id":"old"})");
    dispatch(R"({"type":"stt","text":"hi"}junk)");
    dispatch(R"({"type":"stt","text":"hi","is_final":false})");
    assert(!transcripts && !strcmp(client.session_id, "live"));
    dispatch(R"({"type":"stt","text":"hi"})");
    dispatch(R"({"type":"tts","state":"start"})");
    dispatch(R"({"type":"tts","state":"stop"})");
    assert(transcripts == 1 && starts == 1 && stops == 1);
    dispatch(R"({"type":"mcp","payload":{"method":"notifications/initialized"}})");
    assert(reply.empty());
    request("initialize");
    assert(reply.find("protocolVersion") != std::string::npos);
    request("tools/list");
    assert(reply.find("bt_music_control") != std::string::npos);
    request("unknown");
    assert(reply.find("-32601") != std::string::npos);
    request("tools/call", "[]");
    assert(reply.find("-32602") != std::string::npos);
    call("speaker_set_volume", R"({"volume":100.1})", true);
    call("speaker_set_volume", R"({"volume":4.5})", true);
    call("screen_set_brightness", R"({"brightness":4})", true);
    assert(volume == -1 && brightness == -1);
    call("speaker_set_volume", R"({"volume":0})", false);
    call("screen_set_brightness", R"({"brightness":100})", false);
    assert(volume == 0 && brightness == 100);
    delivered = 0;
    call("bt_music_control", R"({"action":"play"})", true);
    assert(policy == -1);
    delivered = 1;
    call("bt_music_control", R"({"action":"next"})", false);
    assert(command == BT_CMD_NEXT && policy == FOCUS_FORCE_PLAY);
    call("bt_music_control", R"({"action":"pause"})", false);
    assert(command == BT_CMD_PAUSE && policy == FOCUS_STAY_PAUSED);
    xz_ipc_msg_t track{};
    strcpy(track.text, "test track");
    xiaozhi_mcp_update_bt_track(&track);
    call("bt_get_now_playing", "{}", false);
    assert(reply.find("test track") != std::string::npos);
    puts("PASS protocol: session, JSON, STT/TTS, MCP, validation, IPC and track snapshot");
}
