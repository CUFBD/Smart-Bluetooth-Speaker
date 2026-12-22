// xiaozhi_client.h

#ifndef XIAOZHI_CLIENT_H
#define XIAOZHI_CLIENT_H

#include "xiaozhi_ws.h"
#include "xiaozhi_iot.h"

// 小智客户端状态
typedef enum
{
    XIAOZHI_STATE_IDLE,
    XIAOZHI_STATE_ACTIVATING,
    XIAOZHI_STATE_WAITING_ACTIVATION, // 等待用户输入激活码
    XIAOZHI_STATE_ACTIVATED,
    XIAOZHI_STATE_WS_CONNECTED,
    XIAOZHI_STATE_LISTENING,  // 监听中（录音）
    XIAOZHI_STATE_PROCESSING, // 处理中（等待响应）
    XIAOZHI_STATE_SPEAKING,   // 播放中（TTS）
    XIAOZHI_STATE_ERROR
} xiaozhi_state_t;

// 状态变化回调
typedef void (*xiaozhi_state_cb_t)(xiaozhi_state_t state);

// STT结果回调
typedef void (*xiaozhi_stt_cb_t)(const char *text, int is_final);

// LLM回复回调
typedef void (*xiaozhi_llm_cb_t)(const char *text, const char *emotion);

// 音频数据回调
typedef void (*xiaozhi_audio_cb_t)(const uint8_t *data, size_t len);

// iot消息处理回调
typedef int (*xiaozhi_iot_cb_t)(xiaozhi_iot_t *iot, cJSON *json);

// 回调集合
typedef struct
{
    xiaozhi_state_cb_t on_state_change;
    xiaozhi_stt_cb_t on_stt;
    xiaozhi_llm_cb_t on_llm;
    xiaozhi_audio_cb_t on_audio;
    xiaozhi_iot_cb_t on_iot;
} xiaozhi_callback_t;

// 小智客户端结构
typedef struct
{
    xiaozhi_state_t state;
    xiaozhi_callback_t callbacks;

    // 设备信息
    char uuid[64];
    char mac_addr[18];
    char ws_token[256];
    char activation_code[16];
    char session_id[64];

    // WebSocket
    xiaozhi_ws_t ws;

    // 状态标志
    int tts_playing;

    // IPC socket
    int sock_to_ui;
    int sock_to_sound;

    char test_audio_path[256];
} xiaozhi_client_t;

// C and C++ share this layout. The UI status is independent of the session ID.
static inline void xiaozhi_set_state(xiaozhi_client_t *client, xiaozhi_state_t state) {
    __atomic_store_n(&client->state, state, __ATOMIC_RELAXED);
}
static inline xiaozhi_state_t xiaozhi_get_state(const xiaozhi_client_t *client) {
    return __atomic_load_n(&client->state, __ATOMIC_RELAXED);
}

/**
 * @brief 初始化小智客户端
 * @param client 客户端实例
 * @return 0成功, -1失败
 */
int xiaozhi_init(xiaozhi_client_t *client);

/**
 * @brief 执行设备激活
 * @param client 客户端实例
 * @return 0 已激活成功, 1 需要输入激活码, -1 失败
 */
int xiaozhi_activate(xiaozhi_client_t *client);

/**
 * @brief 建立WebSocket连接
 * @param client 客户端实例
 * @return 0成功, -1失败
 */
int xiaozhi_connect(xiaozhi_client_t *client);

/**
 * @brief 发送Hello消息
 * @param client 客户端实例
 * @return 发送字节数, -1失败
 */
int xiaozhi_send_hello(xiaozhi_client_t *client);

/**
 * @brief 发送IoT描述符
 * @param client 客户端实例
 * @return 发送字节数, -1失败
 */
int xiaozhi_send_iot_descriptors(xiaozhi_client_t *client);

/**
 * @brief 开始监听
 * @param client 客户端实例
 * @param mode 监听模式: "auto" 或 "manual"
 * @return 发送字节数, -1失败
 */
int xiaozhi_send_voice_abort(xiaozhi_client_t *client);
int xiaozhi_start_listen(xiaozhi_client_t *client, const char *mode);

/**
 * @brief 停止监听
 * @param client 客户端实例
 * @return 发送字节数, -1失败
 */
int xiaozhi_stop_listen(xiaozhi_client_t *client);

/**
 * @brief 上报设备状态
 * @param client 客户端实例
 */
void xiaozhi_report_device_status(xiaozhi_client_t *client);

/**
 * @brief 销毁客户端
 * @param client 客户端实例
 */
void xiaozhi_destroy(xiaozhi_client_t *client);

/**
 * @brief WebSocket连接就绪后的初始化
 * @param client 客户端实例
 */
void xiaozhi_on_ws_ready(xiaozhi_client_t *client);

/**
 * @brief 开始测试发送PCM音频文件 (简化工作流程用)
 * @param client 客户端实例
 * @param file_path 音频文件路径
 * @return 0成功, -1失败
 */
int xiaozhi_send_audio_file(xiaozhi_client_t *client, const char *file_path);

#endif
