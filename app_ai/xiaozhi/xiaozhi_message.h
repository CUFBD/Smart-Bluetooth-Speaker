// xiaozhi_message.h

#ifndef XIAOZHI_MESSAGE_H
#define XIAOZHI_MESSAGE_H

#include "cJSON.h"
#include "xiaozhi_client.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 消息处理器类型
 */
typedef void (*message_handler_t)(xiaozhi_client_t *client, cJSON *json);

/**
 * @brief 初始化消息处理器
 */
void xiaozhi_message_init(void);
void xiaozhi_copy_session(const xiaozhi_client_t *client, char *dst, size_t size);

/**
 * @brief 注册消息处理器
 * @param type 消息类型
 * @param handler 处理函数
 */
void xiaozhi_register_handler(const char *type, message_handler_t handler);

/**
 * @brief 分发消息
 * @param client 客户端实例
 * @param data JSON数据
 * @param len 数据长度
 */
void xiaozhi_dispatch_message(xiaozhi_client_t *client, const char *data, size_t len);

/**
 * @brief WebSocket文本消息回调
 * @param data 文本数据
 * @param len 数据长度
 */
void xiaozhi_on_ws_text(const char *data, size_t len);

/**
 * @brief WebSocket二进制消息回调
 * @param data 二进制数据
 * @param len 数据长度
 */
void xiaozhi_on_ws_binary(const uint8_t *data, size_t len);

/**
 * @brief WebSocket状态变化回调
 * @param state 新状态
 */
void xiaozhi_on_ws_state(ws_state_t state);

/**
 * @brief 设置hello消息处理完毕后的回调
 * @param cb 回调函数
 */
void xiaozhi_message_set_hello_done_cb(void (*cb)(void));

#ifdef __cplusplus
}
#endif
#endif
