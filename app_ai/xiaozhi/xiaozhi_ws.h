#ifndef XIAOZHI_WS_H
#define XIAOZHI_WS_H

#include <libwebsockets.h>
#include <pthread.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif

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
    struct WsTransport *transport;
    ws_on_text_cb on_text;
    ws_on_binary_cb on_binary;
    ws_on_state_cb on_state;
} xiaozhi_ws_t;

/* The service thread owns connect, handshake and destroy. Stop producers before destroy. */
ws_state_t xiaozhi_ws_state(const xiaozhi_ws_t *ws);
void xiaozhi_ws_hello_sent(xiaozhi_ws_t *ws);
void xiaozhi_ws_ready(xiaozhi_ws_t *ws);

int  xiaozhi_ws_init(xiaozhi_ws_t *ws);
int  xiaozhi_ws_connect(xiaozhi_ws_t *ws, const char *url, const char *token,
                        const char *device_id, const char *client_id);
int  xiaozhi_ws_send_text(xiaozhi_ws_t *ws, const char *text);
int  xiaozhi_ws_send_binary(xiaozhi_ws_t *ws, const uint8_t *data, size_t len);
int  xiaozhi_ws_send_ping(xiaozhi_ws_t *ws);
void xiaozhi_ws_service(xiaozhi_ws_t *ws);
void xiaozhi_ws_destroy(xiaozhi_ws_t *ws);
void xiaozhi_ws_wake(xiaozhi_ws_t *ws);
int xiaozhi_ws_send_control(xiaozhi_ws_t *ws, const char *text);
void xiaozhi_ws_discard_audio(xiaozhi_ws_t *ws);

#ifdef __cplusplus
}
#endif
#endif
