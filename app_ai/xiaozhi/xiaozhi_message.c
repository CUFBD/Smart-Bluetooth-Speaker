// xiaozhi_message.c - WebSocket 信令分发（接入端侧 MCP、优雅 TTS
// 排水与错误焦点释放）

#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "xiaozhi_audio.h"
#include "xiaozhi_client.h"
#include "xiaozhi_iot.h"
#include "xiaozhi_mcp_local.h"
#include "xiaozhi_message.h"

extern int g_ignore_audio;
extern time_t g_wait_response_time;
extern int g_last_elapsed;

#define MAX_HANDLERS 16

typedef struct {
  const char *type;
  message_handler_t handler;
} message_handler_entry_t;

static message_handler_entry_t handlers[MAX_HANDLERS];
static int handler_count = 0;

static void handle_hello_message(xiaozhi_client_t *client, cJSON *json);
static void handle_stt_message(xiaozhi_client_t *client, cJSON *json);
static void handle_tts_message(xiaozhi_client_t *client, cJSON *json);
static void handle_llm_message(xiaozhi_client_t *client, cJSON *json);
static void handle_iot_message(xiaozhi_client_t *client, cJSON *json);
static void handle_listen_message(xiaozhi_client_t *client, cJSON *json);
static void handle_error_message(xiaozhi_client_t *client, cJSON *json);

void xiaozhi_message_init(void) {
  handler_count = 0;
  xiaozhi_register_handler("hello", handle_hello_message);
  xiaozhi_register_handler("stt", handle_stt_message);
  xiaozhi_register_handler("tts", handle_tts_message);
  xiaozhi_register_handler("llm", handle_llm_message);
  xiaozhi_register_handler("mcp", xiaozhi_mcp_handle_message);
  xiaozhi_register_handler("iot", handle_iot_message);
  xiaozhi_register_handler("listen", handle_listen_message);
  xiaozhi_register_handler("error", handle_error_message);
}

void xiaozhi_register_handler(const char *type, message_handler_t handler) {
  if (handler_count >= MAX_HANDLERS)
    return;
  handlers[handler_count].type = type;
  handlers[handler_count].handler = handler;
  handler_count++;
}

void xiaozhi_dispatch_message(xiaozhi_client_t *client, const char *data,
                              size_t len) {
  cJSON *json = cJSON_ParseWithLength(data, len);
  if (!json) {
    printf("[Message] JSON解析失败\n");
    return;
  }

  cJSON *sid = cJSON_GetObjectItem(json, "session_id");
  if (sid && sid->valuestring && strlen(sid->valuestring) > 0)
    strncpy(client->session_id, sid->valuestring,
            sizeof(client->session_id) - 1);

  cJSON *type = cJSON_GetObjectItem(json, "type");
  if (!type || !cJSON_IsString(type)) {
    cJSON_Delete(json);
    return;
  }

  for (int i = 0; i < handler_count; i++) {
    if (strcmp(handlers[i].type, type->valuestring) == 0) {
      handlers[i].handler(client, json);
      cJSON_Delete(json);
      return;
    }
  }

  printf("[Message] 未知类型 '%s'\n", type->valuestring);
  cJSON_Delete(json);
}

void xiaozhi_on_ws_text(const char *data, size_t len) {
  extern xiaozhi_client_t *g_client_instance;
  if (g_client_instance)
    xiaozhi_dispatch_message(g_client_instance, data, len);
}

void xiaozhi_on_ws_binary(const uint8_t *data, size_t len) {
  extern xiaozhi_client_t *g_client_instance;
  if (g_client_instance && !g_ignore_audio &&
      g_client_instance->callbacks.on_audio)
    g_client_instance->callbacks.on_audio(data, len);
}

void xiaozhi_on_ws_state(ws_state_t state) { printf("[WS] 状态: %d\n", state); }

static void (*g_on_hello_done_cb)(void) = NULL;

void xiaozhi_message_set_hello_done_cb(void (*cb)(void)) {
  g_on_hello_done_cb = cb;
}

static void handle_hello_message(xiaozhi_client_t *client, cJSON *json) {
  cJSON *session_id = cJSON_GetObjectItem(json, "session_id");
  if (session_id && session_id->valuestring) {
    strncpy(client->session_id, session_id->valuestring,
            sizeof(client->session_id) - 1);
    printf("[Hello] session_id: %s\n", client->session_id);
  }

  client->ws.state = WS_STATE_READY;
  if (g_on_hello_done_cb)
    g_on_hello_done_cb();
}

static void handle_stt_message(xiaozhi_client_t *client, cJSON *json) {
  g_wait_response_time = 0;
  g_last_elapsed = -1;

  cJSON *text = cJSON_GetObjectItem(json, "text");
  cJSON *is_final = cJSON_GetObjectItem(json, "is_final");
  const char *t = (text && text->valuestring) ? text->valuestring : "";
  int f = (!is_final || cJSON_IsTrue(is_final)) ? 1 : 0;

  printf("\n*** STT: %s (final=%d) ***\n", t, f);
  if (f && t[0] != '\0')
    xiaozhi_audio_on_cloud_stt(client);
  if (client->callbacks.on_stt)
    client->callbacks.on_stt(t, f);
}

static void handle_llm_message(xiaozhi_client_t *client, cJSON *json) {
  cJSON *text = cJSON_GetObjectItem(json, "text");
  const char *t = (text && text->valuestring) ? text->valuestring : "";
  if (client->callbacks.on_llm) {
    cJSON *emotion = cJSON_GetObjectItem(json, "emotion");
    client->callbacks.on_llm(t, emotion ? emotion->valuestring : NULL);
  }
}

static void handle_tts_message(xiaozhi_client_t *client, cJSON *json) {
  g_wait_response_time = 0;
  g_last_elapsed = -1;

  cJSON *state = cJSON_GetObjectItem(json, "state");
  cJSON *text = cJSON_GetObjectItem(json, "text");
  if (!state || !state->valuestring)
    return;

  /* Ignore late sentence/stop events from an interrupted reply. */
  if (!g_is_speaking && strcmp(state->valuestring, "start") != 0 &&
      (g_ignore_audio || strcmp(state->valuestring, "sentence_start") != 0))
    return;
  printf("\n*** TTS: state=%s ***\n", state->valuestring);

  if (strcmp(state->valuestring, "start") == 0 ||
      strcmp(state->valuestring, "sentence_start") == 0) {
    xiaozhi_audio_mark_tts_start();
    g_ignore_audio = 0;
    client->state = XIAOZHI_STATE_SPEAKING;

    if (strcmp(state->valuestring, "sentence_start") == 0 && text &&
        text->valuestring && strlen(text->valuestring) > 0 &&
        client->callbacks.on_llm) {
      client->callbacks.on_llm(text->valuestring, NULL);
    }
    if (client->callbacks.on_state_change)
      client->callbacks.on_state_change(client->state);
  } else if (strcmp(state->valuestring, "stop") == 0) {
    /* 安全底线：仅通知网络端 TTS 结束，由播放线程播完缓冲并 drain
     * 后再关闭声卡及进入追问窗 */
    xiaozhi_audio_notify_tts_eof(client);
  } else if (strcmp(state->valuestring, "sentence_end") == 0) {
    if (g_is_speaking) client->state = XIAOZHI_STATE_SPEAKING;
  }
}

static void handle_listen_message(xiaozhi_client_t *client, cJSON *json) {
  cJSON *sid = cJSON_GetObjectItem(json, "session_id");
  if (sid && sid->valuestring && strlen(sid->valuestring) > 0)
    strncpy(client->session_id, sid->valuestring,
            sizeof(client->session_id) - 1);

  cJSON *state = cJSON_GetObjectItem(json, "state");
  if (state && state->valuestring && strcmp(state->valuestring, "start") == 0) {
    client->listening = 1;
    client->state = XIAOZHI_STATE_LISTENING;
    if (client->callbacks.on_state_change)
      client->callbacks.on_state_change(client->state);
  }
}

static void handle_iot_message(xiaozhi_client_t *client, cJSON *json) {
  if (client && client->callbacks.on_iot)
    client->callbacks.on_iot(NULL, json);
  else
    xiaozhi_iot_handle_command(NULL, json);
}

static void handle_error_message(xiaozhi_client_t *client, cJSON *json) {
  g_ignore_audio = 0;
  cJSON *code = cJSON_GetObjectItem(json, "code");
  cJSON *message = cJSON_GetObjectItem(json, "message");
  printf("\n!!! ERROR: code=%d, msg=%s !!!\n", code ? code->valueint : 0,
         message && message->valuestring ? message->valuestring : "unknown");
  xiaozhi_audio_abort_and_release_focus(client, "云端服务异常，已恢复待机");
}
