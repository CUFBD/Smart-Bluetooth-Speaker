// xiaozhi_message.cpp - WebSocket 信令分发（接入端侧 MCP、优雅 TTS
// 排水与错误焦点释放）

#include "json_owner.hpp"
#include "xiaozhi_ws.h"
extern "C" {
#include "xiaozhi_message.h"
}
#include "xiaozhi_mcp_local.h"
#include <array>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <mutex>

extern "C" {
#include "xiaozhi_audio.h"
}

static void handle_hello_message(xiaozhi_client_t *client, cJSON *json);
static void handle_stt_message(xiaozhi_client_t *client, cJSON *json);
static void handle_tts_message(xiaozhi_client_t *client, cJSON *json);
static void handle_llm_message(xiaozhi_client_t *client, cJSON *json);
static void handle_iot_message(xiaozhi_client_t *client, cJSON *json);
static void handle_listen_message(xiaozhi_client_t *client, cJSON *json);
static void handle_error_message(xiaozhi_client_t *client, cJSON *json);

namespace {
struct Route {
    std::string_view type;
    message_handler_t handle;
};
constexpr Route routes[] = {
    {"hello", handle_hello_message}, {"stt", handle_stt_message},
    {"tts", handle_tts_message}, {"llm", handle_llm_message},
    {"mcp", xiaozhi_mcp_handle_message}, {"iot", handle_iot_message},
    {"listen", handle_listen_message}, {"error", handle_error_message},
};
// Preserve the C registration API for application-specific handlers.
std::array<Route, 8> extensions{};

message_handler_t lookup(std::string_view type) {
    for (const auto &route : routes)
        if (route.type == type) return route.handle;
    for (const auto &route : extensions)
        if (route.type == type) return route.handle;
    return nullptr;
}
}

// Only the WS service thread writes the session. Audio producers take a copy.
static std::mutex session_lock;

void xiaozhi_copy_session(const xiaozhi_client_t *client, char *dst, size_t size) {
    std::lock_guard lock(session_lock);
    snprintf(dst, size, "%s", client->session_id);
}

void xiaozhi_message_init(void) { extensions.fill({}); }

void xiaozhi_register_handler(const char *type, message_handler_t handler) {
    if (!type || !*type || !handler || lookup(type)) return;
    for (auto &slot : extensions) {
        if (!slot.handle) {
            slot = {type, handler};
            return;
        }
    }
}

void xiaozhi_dispatch_message(xiaozhi_client_t *client, const char *data, size_t len) {
    if (!client || !data || !len || len > 65536) return;
    const char *end = nullptr;
    speaker::Json root(cJSON_ParseWithLengthOpts(data, len, &end, false));
    if (!root || !cJSON_IsObject(root.get())) return;
    while (end < data + len && (*end == ' ' || *end == '\t' || *end == '\r' || *end == '\n'))
        ++end;
    if (end != data + len) return;
    const auto *type = cJSON_GetObjectItemCaseSensitive(root.get(), "type");
    if (!cJSON_IsString(type)) return;
    const auto handle = lookup(type->valuestring);
    if (!handle) return;

    // Only a successful hello can replace an established session.
    const auto *sid = cJSON_GetObjectItemCaseSensitive(root.get(), "session_id");
    if (sid && (!cJSON_IsString(sid) || strlen(sid->valuestring) >= sizeof(client->session_id)))
        return;
    if (sid && *sid->valuestring && strcmp(type->valuestring, "hello") != 0 &&
        client->session_id[0] && strcmp(client->session_id, sid->valuestring) != 0) return;
    handle(client, root.get());
}

void xiaozhi_on_ws_text(const char *data, size_t len) {
  extern xiaozhi_client_t *g_client_instance;
  if (g_client_instance)
    xiaozhi_dispatch_message(g_client_instance, data, len);
}

void xiaozhi_on_ws_binary(const uint8_t *data, size_t len) {
  extern xiaozhi_client_t *g_client_instance;
  if (g_client_instance && xiaozhi_audio_is_speaking() &&
      g_client_instance->callbacks.on_audio)
    g_client_instance->callbacks.on_audio(data, len);
}

void xiaozhi_on_ws_state(ws_state_t state) {
  extern xiaozhi_client_t *g_client_instance;
  if (!g_client_instance) return;
  if (state == WS_STATE_CONNECTED) {
    {
      std::lock_guard lock(session_lock);
      g_client_instance->session_id[0] = '\0';
    }
    xiaozhi_on_ws_ready(g_client_instance);
  } else if (state == WS_STATE_ERROR)
    xiaozhi_audio_abort_and_release_focus(g_client_instance, "网络重连中...");
}

static void (*g_on_hello_done_cb)(void) = NULL;

void xiaozhi_message_set_hello_done_cb(void (*cb)(void)) {
  g_on_hello_done_cb = cb;
}

static void handle_hello_message(xiaozhi_client_t *client, cJSON *json) {
  if (xiaozhi_ws_state(&client->ws) != WS_STATE_HELLO_SENT) return;
  cJSON *session_id = cJSON_GetObjectItemCaseSensitive(json, "session_id");
  if (session_id && session_id->valuestring) {
    std::lock_guard lock(session_lock);
    strncpy(client->session_id, session_id->valuestring,
            sizeof(client->session_id) - 1);
    client->session_id[sizeof(client->session_id) - 1] = 0;
  }

  xiaozhi_ws_ready(&client->ws);
  if (g_on_hello_done_cb)
    g_on_hello_done_cb();
}

static void handle_stt_message(xiaozhi_client_t *client, cJSON *json) {

  cJSON *text = cJSON_GetObjectItemCaseSensitive(json, "text");
  cJSON *is_final = cJSON_GetObjectItemCaseSensitive(json, "is_final");
  const char *t = (text && text->valuestring) ? text->valuestring : "";
  int f = (!is_final || cJSON_IsTrue(is_final)) ? 1 : 0;

  printf("\n*** STT: %s (final=%d) ***\n", t, f);
  if (f && t[0] != '\0')
    xiaozhi_audio_on_cloud_stt(client);
  if (client->callbacks.on_stt)
    client->callbacks.on_stt(t, f);
}

static void handle_llm_message(xiaozhi_client_t *client, cJSON *json) {
  cJSON *text = cJSON_GetObjectItemCaseSensitive(json, "text");
  const char *t = (text && text->valuestring) ? text->valuestring : "";
  if (client->callbacks.on_llm) {
    cJSON *emotion = cJSON_GetObjectItemCaseSensitive(json, "emotion");
    client->callbacks.on_llm(t, emotion ? emotion->valuestring : NULL);
  }
}

static void handle_tts_message(xiaozhi_client_t *client, cJSON *json) {

  cJSON *state = cJSON_GetObjectItemCaseSensitive(json, "state");
  cJSON *text = cJSON_GetObjectItemCaseSensitive(json, "text");
  if (!state || !state->valuestring)
    return;

  int sentence = strcmp(state->valuestring, "sentence_start") == 0;
  if (sentence || strcmp(state->valuestring, "start") == 0) {
    if (!xiaozhi_audio_mark_tts_start(sentence)) return;
  } else if (!xiaozhi_audio_is_speaking()) return;
  printf("\n*** TTS: state=%s ***\n", state->valuestring);

  if (strcmp(state->valuestring, "start") == 0 ||
      strcmp(state->valuestring, "sentence_start") == 0) {
    xiaozhi_set_state(client, XIAOZHI_STATE_SPEAKING);

    if (strcmp(state->valuestring, "sentence_start") == 0 && text &&
        text->valuestring && strlen(text->valuestring) > 0 &&
        client->callbacks.on_llm) {
      client->callbacks.on_llm(text->valuestring, NULL);
    }
    if (client->callbacks.on_state_change)
      client->callbacks.on_state_change(xiaozhi_get_state(client));
  } else if (strcmp(state->valuestring, "stop") == 0) {
    /* 安全底线：仅通知网络端 TTS 结束，由播放线程播完缓冲并 drain
     * 后再关闭声卡及进入追问窗 */
    xiaozhi_audio_notify_tts_eof(client);
  } else if (strcmp(state->valuestring, "sentence_end") == 0) {
    if (xiaozhi_audio_is_speaking()) xiaozhi_set_state(client, XIAOZHI_STATE_SPEAKING);
  }
}

static void handle_listen_message(xiaozhi_client_t *client, cJSON *json) {
  cJSON *state = cJSON_GetObjectItemCaseSensitive(json, "state");
  if (state && state->valuestring && strcmp(state->valuestring, "start") == 0) {
    xiaozhi_set_state(client, XIAOZHI_STATE_LISTENING);
    if (client->callbacks.on_state_change)
      client->callbacks.on_state_change(xiaozhi_get_state(client));
  }
}

static void handle_iot_message(xiaozhi_client_t *client, cJSON *json) {
  if (client && client->callbacks.on_iot)
    client->callbacks.on_iot(NULL, json);
  else
    xiaozhi_iot_handle_command(NULL, json);
}

static void handle_error_message(xiaozhi_client_t *client, cJSON *json) {
  cJSON *code = cJSON_GetObjectItemCaseSensitive(json, "code");
  cJSON *message = cJSON_GetObjectItemCaseSensitive(json, "message");
  printf("\n!!! ERROR: code=%d, msg=%s !!!\n", code ? code->valueint : 0,
         message && message->valuestring ? message->valuestring : "unknown");
  xiaozhi_audio_abort_and_release_focus(client, "云端服务异常，已恢复待机");
}
