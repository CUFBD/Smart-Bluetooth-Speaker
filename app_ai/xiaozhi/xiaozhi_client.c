// xiaozhi_client.c - 极简版, 无音频线程

#include "xiaozhi_client.h"
#include "cJSON.h"
#include "xiaozhi_config.h"
#include <curl/curl.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

extern volatile const char *g_debug_marker;
/* 仅更新内存标记，绝不在实时语音路径同步 open+fsync 写 NAND Flash (/mnt/UDISK) 阻塞线程；
 * 真正崩溃时由 main.c 的 crash_handler 统一把 g_debug_marker 与调用栈落盘。 */
#define DBG(x)                                                                 \
  do {                                                                         \
    g_debug_marker = x;                                                        \
  } while (0)
#include "xiaozhi_iot.h"
#include "xiaozhi_message.h"

// 获取MAC地址
static int get_mac_address(char *mac, size_t size) {
  FILE *fp = fopen("/sys/class/net/wlan0/address", "r");
  if (!fp)
    fp = fopen("/sys/class/net/eth0/address", "r");
  if (!fp) {
    strncpy(mac, "00:00:00:00:00:00", size);
    return -1;
  }
  if (fgets(mac, size, fp)) {
    char *nl = strchr(mac, '\n');
    if (nl)
      *nl = '\0';
  }
  fclose(fp);
  return 0;
}

// CURL响应回调
static size_t write_callback(void *ptr, size_t size, size_t nmemb,
                             void *userdata) {
  size_t realsize = size * nmemb;
  char **response = (char **)userdata;
  size_t old_len = (*response) ? strlen(*response) : 0;
  char *newbuf = realloc(*response, old_len + realsize + 1);
  if (!newbuf)
    return 0;
  *response = newbuf;
  memcpy(*response + old_len, ptr, realsize);
  (*response)[old_len + realsize] = '\0';
  return realsize;
}

// ============== 初始化 ==============
int xiaozhi_init(xiaozhi_client_t *client) {
  memset(client, 0, sizeof(xiaozhi_client_t));
  client->state = XIAOZHI_STATE_IDLE;

  extern xiaozhi_client_t *g_client_instance;
  g_client_instance = client;

  xiaozhi_config_init();
  xiaozhi_message_init();

  if (xiaozhi_ws_init(&client->ws) != 0)
    return -1;

  client->ws.on_text = xiaozhi_on_ws_text;
  client->ws.on_binary = xiaozhi_on_ws_binary;
  client->ws.on_state = xiaozhi_on_ws_state;

  return 0;
}

// ============== 激活 ==============
int xiaozhi_activate(xiaozhi_client_t *client) {
  CURL *curl = NULL;
  struct curl_slist *headers = NULL;
  char *response = NULL;
  int ret = -1;

  client->state = XIAOZHI_STATE_ACTIVATING;

  get_mac_address(client->mac_addr, sizeof(client->mac_addr));
  xiaozhi_config_get_uuid(client->uuid, sizeof(client->uuid), client->mac_addr);
  xiaozhi_config_save_device_id(client->mac_addr);

  printf("[Client] MAC: %s, UUID: %s\n", client->mac_addr, client->uuid);

  // 尝试读取已保存的Token
  xiaozhi_config_get_token(client->ws_token, sizeof(client->ws_token));

  // 构建请求
  cJSON *root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "uuid", client->uuid);
  cJSON *app = cJSON_CreateObject();
  cJSON_AddStringToObject(app, "name", XIAOZHI_APP_NAME);
  cJSON_AddStringToObject(app, "version", XIAOZHI_APP_VERSION);
  cJSON_AddItemToObject(root, "application", app);
  cJSON *board = cJSON_CreateObject();
  cJSON_AddStringToObject(board, "type", XIAOZHI_BOARD_TYPE);
  cJSON_AddStringToObject(board, "name", XIAOZHI_BOARD_NAME);
  cJSON_AddItemToObject(root, "board", board);

  char *json_str = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);

  curl = curl_easy_init();
  if (!curl) {
    free(json_str);
    return -1;
  }

  char device_id_header[64];
  snprintf(device_id_header, sizeof(device_id_header), "Device-Id: %s",
           client->mac_addr);

  headers = curl_slist_append(headers, "Content-Type: application/json");
  headers = curl_slist_append(headers, device_id_header);
  headers = curl_slist_append(headers, "User-Agent: " XIAOZHI_USER_AGENT);

  curl_easy_setopt(curl, CURLOPT_URL, XIAOZHI_OTA_URL);
  curl_easy_setopt(curl, CURLOPT_POST, 1L);
  curl_easy_setopt(curl, CURLOPT_POSTFIELDS, json_str);
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_callback);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 0L);
  curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 0L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, 30L);
  curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

  CURLcode res = curl_easy_perform(curl);

  if (res == CURLE_OK && response) {
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
    printf("[Client] HTTP状态码: %ld\n", http_code);
    printf("[Client] 激活响应: %s\n", response);

    cJSON *resp = cJSON_Parse(response);
    if (resp) {
      // 检查激活码
      cJSON *activation = cJSON_GetObjectItem(resp, "activation");
      if (activation) {
        cJSON *code = cJSON_GetObjectItem(activation, "code");
        if (code && code->valuestring && strlen(code->valuestring) > 0) {
          strncpy(client->activation_code, code->valuestring,
                  sizeof(client->activation_code) - 1);
          client->state = XIAOZHI_STATE_WAITING_ACTIVATION;
          ret = 1;
          cJSON_Delete(resp);
          goto cleanup;
        }
      }

      // 检查Token
      cJSON *ws = cJSON_GetObjectItem(resp, "websocket");
      if (ws) {
        cJSON *token = cJSON_GetObjectItem(ws, "token");
        if (token && token->valuestring && strlen(token->valuestring) > 0) {
          strncpy(client->ws_token, token->valuestring,
                  sizeof(client->ws_token) - 1);
          client->state = XIAOZHI_STATE_ACTIVATED;
          ret = 0;
          xiaozhi_config_save_token(client->ws_token);
        }
      }
      cJSON_Delete(resp);
    }
  } else {
    printf("[Client] 激活失败: %s (code=%d)\n", curl_easy_strerror(res),
           (int)res);
    client->state = XIAOZHI_STATE_ERROR;
  }

cleanup:
  curl_easy_cleanup(curl);
  curl_slist_free_all(headers);
  free(json_str);
  if (response)
    free(response);
  return ret;
}

// ============== 连接 ==============
int xiaozhi_connect(xiaozhi_client_t *client) {
  return xiaozhi_ws_connect(&client->ws, XIAOZHI_WS_URL, client->ws_token,
                            client->mac_addr, client->uuid);
}

// ============== 发送Hello ==============
int xiaozhi_send_hello(xiaozhi_client_t *client) {
  // 声明端侧 MCP 支持，启用云端 JSON-RPC 2.0 工具发现与调用
  const char *hello =
      "{\"type\":\"hello\",\"version\":1,\"features\":{\"mcp\":true},"
      "\"transport\":\"websocket\",\"audio_params\":{\"format\":\"opus\","
      "\"sample_rate\":16000,\"channels\":1,\"frame_duration\":60}}";

  printf("[Client] 发送 hello\n");
  int ret = xiaozhi_ws_send_text(&client->ws, hello);
  if (ret > 0) {
    client->ws.state = WS_STATE_HELLO_SENT;
  }
  return ret;
}

// ============== Listen Start ==============
int xiaozhi_start_listen(xiaozhi_client_t *client, const char *mode) {
  DBG("start_listen:enter");
  cJSON *root = cJSON_CreateObject();
  DBG("start_listen:cJSON_create");
  cJSON_AddStringToObject(root, "session_id", client->session_id);
  cJSON_AddStringToObject(root, "type", "listen");
  cJSON_AddStringToObject(root, "state", "start");
  cJSON_AddStringToObject(root, "mode", mode ? mode : "manual");

  char *s = cJSON_PrintUnformatted(root);
  DBG("start_listen:json_done");
  cJSON_Delete(root);

  if (!s) {
    printf("[Client] JSON serialize failed\n");
    return -1;
  }
  printf("[Client] 发送 listen start: %s\n", s);
  fflush(stdout);
  DBG("start_listen:before_ws_send");
  int ret = xiaozhi_ws_send_text(&client->ws, s);
  DBG("start_listen:after_ws_send");
  free(s);
  client->listening = 1;
  client->state = XIAOZHI_STATE_LISTENING;
  DBG("start_listen:done");
  return ret;
}

time_t g_wait_response_time = 0;
int g_last_elapsed = -1; // 全局变量，方便在取消等待时重置

// ============== Listen Stop ==============
int xiaozhi_stop_listen(xiaozhi_client_t *client) {

  cJSON *root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "session_id", client->session_id);
  cJSON_AddStringToObject(root, "type", "listen");
  cJSON_AddStringToObject(root, "state", "stop");

  char *s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);

  printf("[Client] 发送 listen stop: %s\n", s);
  int ret = xiaozhi_ws_send_text(&client->ws, s);
  free(s);

  g_wait_response_time = time(NULL);

  return ret;
}

// 中止消息
static int send_abort_reason(xiaozhi_client_t *client, const char *reason);
int xiaozhi_send_voice_abort(xiaozhi_client_t *client) {
  return send_abort_reason(client, "voice_detected");
}
int xiaozhi_send_abort(xiaozhi_client_t *client) {
  return send_abort_reason(client, "wake_word_detected");
}
static int send_abort_reason(xiaozhi_client_t *client, const char *reason) {
  cJSON *root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "session_id", client->session_id);
  cJSON_AddStringToObject(root, "type", "abort");
  cJSON_AddStringToObject(root, "reason", reason);

  char *s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);

  printf("[Client] 发送 abort: %s\n", s);
  int ret = xiaozhi_ws_send_text(&client->ws, s);
  free(s);

  return ret;
}

// 唤醒词检测
int xiaozhi_send_listen_detect(xiaozhi_client_t *client,
                               const char *wake_word) {

  cJSON *root = cJSON_CreateObject();
  cJSON_AddStringToObject(root, "session_id", client->session_id);
  cJSON_AddStringToObject(root, "type", "listen");
  cJSON_AddStringToObject(root, "state", "detect");
  cJSON_AddStringToObject(root, "text", wake_word);

  char *s = cJSON_PrintUnformatted(root);
  cJSON_Delete(root);

  printf("[Client] 发送 listen detect: %s\n", s);
  int ret = xiaozhi_ws_send_text(&client->ws, s);
  free(s);

  return ret;
}

// ============== 连接就绪 ==============
void xiaozhi_on_ws_ready(xiaozhi_client_t *client) {
  printf("[Client] WebSocket就绪, 发送hello...\n");
  client->state = XIAOZHI_STATE_WS_CONNECTED;
  if (client->callbacks.on_state_change) {
    client->callbacks.on_state_change(XIAOZHI_STATE_WS_CONNECTED);
  }
  xiaozhi_send_hello(client);
}

// ============== 销毁 ==============
void xiaozhi_destroy(xiaozhi_client_t *client) {
  if (client) {
    xiaozhi_ws_destroy(&client->ws);
    extern xiaozhi_client_t *g_client_instance;
    g_client_instance = NULL;
  }
}

// IoT 描述符的函数
int xiaozhi_send_iot_descriptors(xiaozhi_client_t *client) {

  cJSON *iot = xiaozhi_iot_create_descriptors();
  if (!iot) {
    printf("创建IoT描述符失败！\n");
    return 0;
  }
  char *json_str = cJSON_PrintUnformatted(iot);
  cJSON_Delete(iot);
  xiaozhi_ws_send_text(&client->ws, json_str);
  free(json_str);

  return 0;
}
void xiaozhi_report_device_status(xiaozhi_client_t *client) {}
