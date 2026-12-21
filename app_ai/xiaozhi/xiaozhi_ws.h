#ifndef XIAOZHI_WS_H
#define XIAOZHI_WS_H

#include <libwebsockets.h>
#include <pthread.h>
#include <time.h>

#define WS_TX_QUEUE_SIZE 256
#define WS_MAX_FRAG_SIZE (64 * 1024)

typedef struct
{
    uint8_t *data;
    size_t len;
    int is_binary;
} ws_tx_msg_t;

typedef enum
{
    WS_STATE_DISCONNECTED,
    WS_STATE_CONNECTING,
    WS_STATE_CONNECTED,
    WS_STATE_HELLO_SENT,
    WS_STATE_READY,
    WS_STATE_ERROR
} ws_state_t;

typedef void (*ws_on_text_cb)(const char *data, size_t len);
typedef void (*ws_on_binary_cb)(const uint8_t *data, size_t len);
typedef void (*ws_on_state_cb)(ws_state_t state);

typedef struct
{
    struct lws_context *context;
    struct lws *wsi;
    ws_state_t state;
    time_t last_ping_time;

    ws_on_text_cb on_text;
    ws_on_binary_cb on_binary;
    ws_on_state_cb on_state;

    ws_tx_msg_t tx_queue[WS_TX_QUEUE_SIZE];
    int tx_head;
    int tx_tail;
    pthread_mutex_t tx_mutex;

    /* 跨帧文本分片重组缓冲（防止大尺寸 MCP initialize / LLM JSON 被腰斩） */
    char  *rx_frag_buf;
    size_t rx_frag_len;
    size_t rx_frag_cap;

    char url[256];
    char token[256];
    char device_id[32];
    char client_id[64];
} xiaozhi_ws_t;

int  xiaozhi_ws_init(xiaozhi_ws_t *ws);
int  xiaozhi_ws_connect(xiaozhi_ws_t *ws, const char *url, const char *token,
                        const char *device_id, const char *client_id);
int  xiaozhi_ws_send_text(xiaozhi_ws_t *ws, const char *text);
int  xiaozhi_ws_send_binary(xiaozhi_ws_t *ws, const uint8_t *data, size_t len);
int  xiaozhi_ws_send_ping(xiaozhi_ws_t *ws);
void xiaozhi_ws_service(xiaozhi_ws_t *ws);
void xiaozhi_ws_destroy(xiaozhi_ws_t *ws);
void xiaozhi_ws_flush_queue(xiaozhi_ws_t *ws);

#endif
