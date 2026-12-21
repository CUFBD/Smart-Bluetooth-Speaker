#ifndef UDP_PROTOCOL_H
#define UDP_PROTOCOL_H


#include <stdint.h>
#include <stdbool.h>

// 端口定义
#define PORT_AI_TO_SOUND    5676
#define PORT_SOUND_TO_AI    5677
#define PORT_AI_TO_UI      5679


// 消息类型（预留WebSocket对应类型）
typedef enum {
    MSG_START_RECORD = 1,    // 开始录音 (UI→Sound)
    MSG_STOP_RECORD,         // 停止录音 (UI→Sound)
    MSG_RECORD_DONE,         // 录音完成 (Sound→AI)
    MSG_AUDIO_DATA,          // 录音数据 (Sound→AI) - 对应WebSocket二进制帧
    MSG_ASR_RESULT,          // 识别结果 (AI→UI) - 对应WebSocket文本帧
    MSG_LLM_REPLY,           // LLM回复 (AI→UI)
    MSG_TTS_DATA,            // TTS音频数据 (AI→Sound) - 对应WebSocket二进制帧
    MSG_STATUS,              // 状态更新 (AI→UI)
    MSG_ERROR,               // 错误信息 (AI→UI)
    MSG_TOKEN_REFRESH,       // 刷新Token (UI→AI)
    // === 未来WebSocket用 ===
    MSG_WEBSOCKET_CONNECT,   // 建立WebSocket连接
    MSG_WEBSOCKET_DISCONNECT, // 关闭WebSocket连接
    MSG_WEBSOCKET_BINARY,    // WebSocket二进制数据（预留）
    MSG_WEBSOCKET_TEXT       // WebSocket文本数据（预留）
} msg_type_t;

// 消息结构
typedef struct {
    msg_type_t type;
    char data[4096];
    int  data_len;
} ipc_msg_t;

// UDP端点创建
int udp_sender_create(int port);
int udp_receiver_create(int port);

// 消息发送/接收
int udp_send(int sockfd, const ipc_msg_t *msg);
int udp_send_to(int sockfd, const ipc_msg_t *msg, int dest_port);
int udp_recv(int sockfd, ipc_msg_t *msg);
int udp_send_text(int sockfd, msg_type_t type, const char *text);

#endif
