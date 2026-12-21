// xiaozhi_ws.c - WebSocket 通信层（含 16KB 接收缓冲 + 分片重组 + 超时焦点释放）

#include <fcntl.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "xiaozhi_audio.h"
#include "xiaozhi_client.h"
#include "xiaozhi_config.h"
#include "xiaozhi_ws.h"

extern volatile const char *g_debug_marker;
#define DBG(x) do { g_debug_marker = x; } while(0)

xiaozhi_ws_t *g_ws_instance = NULL;

static int xiaozhi_ws_callback(struct lws *wsi, enum lws_callback_reasons reason,
                               void *user, void *in, size_t len);

#define WS_LOCK(ws)   pthread_mutex_lock(&(ws)->tx_mutex)
#define WS_UNLOCK(ws) pthread_mutex_unlock(&(ws)->tx_mutex)

static const struct lws_protocols protocols[] = {
    {
        "xiaozhi-protocol",
        xiaozhi_ws_callback,
        sizeof(xiaozhi_ws_t *),
        16384, /* 扩容至 16KB，避免常规 MCP initialize 帧触发分片 */
    },
    {NULL, NULL, 0, 0}
};

static void handle_rx_text_fragment(struct lws *wsi, xiaozhi_ws_t *ws, const char *in, size_t len)
{
    int is_first = lws_is_first_fragment(wsi);
    int is_final = lws_is_final_fragment(wsi);

    /* 快路径：单帧完整报文，零拷贝直接派发 */
    if (is_first && is_final) {
        ws->rx_frag_len = 0;
        printf("\n>>>>> 收到文本 (%zu bytes): %.*s\n", len, (int)len, in);
        if (ws->on_text)
            ws->on_text(in, len);
        return;
    }

    if (is_first)
        ws->rx_frag_len = 0;

    if (ws->rx_frag_len + len > WS_MAX_FRAG_SIZE) {
        fprintf(stderr, "[WS] RX fragment overflow (>64KB), dropping frame\n");
        ws->rx_frag_len = 0;
        return;
    }

    if (ws->rx_frag_len + len + 1 > ws->rx_frag_cap) {
        size_t new_cap = (ws->rx_frag_len + len + 4096) & ~((size_t)4095);
        char *nb = (char *)realloc(ws->rx_frag_buf, new_cap);
        if (!nb) {
            ws->rx_frag_len = 0;
            return;
        }
        ws->rx_frag_buf = nb;
        ws->rx_frag_cap = new_cap;
    }

    memcpy(ws->rx_frag_buf + ws->rx_frag_len, in, len);
    ws->rx_frag_len += len;
    ws->rx_frag_buf[ws->rx_frag_len] = '\0';

    if (is_final) {
        printf("\n>>>>> 收到重组文本 (%zu bytes)\n", ws->rx_frag_len);
        if (ws->on_text)
            ws->on_text(ws->rx_frag_buf, ws->rx_frag_len);
        ws->rx_frag_len = 0;
    }
}

static int xiaozhi_ws_callback(struct lws *wsi, enum lws_callback_reasons reason,
                               void *user, void *in, size_t len)
{
    (void)user;
    xiaozhi_ws_t *ws = g_ws_instance;
    if (!ws)
        return 0;

    switch (reason)
    {
    case LWS_CALLBACK_CLIENT_APPEND_HANDSHAKE_HEADER:
    {
        unsigned char **p = (unsigned char **)in;
        unsigned char *end = (*p) + len;
        char token_value[512];

        snprintf(token_value, sizeof(token_value), "Bearer %s", ws->token);
        if (lws_add_http_header_by_token(wsi, WSI_TOKEN_HTTP_AUTHORIZATION,
                                         (unsigned char *)token_value, (int)strlen(token_value), p, end))
            return -1;
        if (lws_add_http_header_by_name(wsi, (unsigned char *)"Protocol-Version:",
                                        (unsigned char *)"1", 1, p, end))
            return -1;
        if (lws_add_http_header_by_name(wsi, (unsigned char *)"Device-Id:",
                                        (unsigned char *)ws->device_id, (int)strlen(ws->device_id), p, end))
            return -1;
        if (lws_add_http_header_by_name(wsi, (unsigned char *)"Client-Id:",
                                        (unsigned char *)ws->client_id, (int)strlen(ws->client_id), p, end))
            return -1;
        break;
    }

    case LWS_CALLBACK_CLIENT_ESTABLISHED:
        printf("[WS] ===== 连接已建立 =====\n");
        ws->state = WS_STATE_CONNECTED;
        ws->rx_frag_len = 0;
        if (ws->on_state)
            ws->on_state(WS_STATE_CONNECTED);
        {
            extern xiaozhi_client_t *g_client_instance;
            if (g_client_instance)
                xiaozhi_on_ws_ready(g_client_instance);
        }
        break;

    case LWS_CALLBACK_CLIENT_RECEIVE:
        if (lws_frame_is_binary(wsi)) {
            if (ws->on_binary)
                ws->on_binary((const uint8_t *)in, len);
        } else {
            handle_rx_text_fragment(wsi, ws, (const char *)in, len);
        }
        break;

    case LWS_CALLBACK_CLIENT_WRITEABLE:
        WS_LOCK(ws);
        if (ws->tx_head != ws->tx_tail)
        {
            ws_tx_msg_t msg = ws->tx_queue[ws->tx_head];
            ws->tx_queue[ws->tx_head].data = NULL;
            ws->tx_head = (ws->tx_head + 1) % WS_TX_QUEUE_SIZE;
            int has_more = (ws->tx_head != ws->tx_tail);
            WS_UNLOCK(ws);

            uint8_t *buf = (uint8_t *)malloc(LWS_PRE + msg.len);
            if (buf)
            {
                if (msg.data && msg.len > 0)
                    memcpy(buf + LWS_PRE, msg.data, msg.len);
                int flags = LWS_WRITE_TEXT;
                if (msg.is_binary == 2)
                    flags = LWS_WRITE_PING;
                else if (msg.is_binary == 1)
                    flags = LWS_WRITE_BINARY;

                int ret = lws_write(wsi, buf + LWS_PRE, msg.len, (enum lws_write_protocol)flags);
                free(buf);
                if (msg.data)
                    free(msg.data);

                if (ret < 0) {
                    printf("[WS] lws_write 失败，连接断开\n");
                    return -1;
                }
                if (has_more)
                    lws_callback_on_writable(wsi);
            }
            else if (msg.data)
            {
                free(msg.data);
            }
        }
        else
        {
            WS_UNLOCK(ws);
        }
        break;

    case LWS_CALLBACK_CLIENT_CLOSED:
    case LWS_CALLBACK_CLIENT_CONNECTION_ERROR:
        printf("[WS] 连接关闭/错误\n");
        ws->state = WS_STATE_ERROR;
        ws->wsi = NULL;
        ws->rx_frag_len = 0;
        if (ws->on_state)
            ws->on_state(ws->state);
        break;

    case LWS_CALLBACK_WSI_DESTROY:
        if (ws->wsi == wsi)
            ws->wsi = NULL;
        break;

    case LWS_CALLBACK_EVENT_WAIT_CANCELLED:
        if (ws->wsi && ws->state >= WS_STATE_CONNECTED)
            lws_callback_on_writable(ws->wsi);
        break;

    default:
        break;
    }
    return 0;
}

int xiaozhi_ws_init(xiaozhi_ws_t *ws)
{
    memset(ws, 0, sizeof(xiaozhi_ws_t));
    ws->state = WS_STATE_DISCONNECTED;
    ws->last_ping_time = time(NULL);
    g_ws_instance = ws;
    pthread_mutex_init(&ws->tx_mutex, NULL);

    struct lws_context_creation_info info;
    memset(&info, 0, sizeof(info));
    info.port = CONTEXT_PORT_NO_LISTEN;
    info.protocols = protocols;
    info.gid = -1;
    info.uid = -1;
    info.options = LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT;
    info.ssl_options_set = LWS_SERVER_OPTION_DISABLE_OS_CA_CERTS;

    ws->context = lws_create_context(&info);
    return ws->context ? 0 : -1;
}

int xiaozhi_ws_connect(xiaozhi_ws_t *ws, const char *url, const char *token,
                       const char *device_id, const char *client_id)
{
    strncpy(ws->url, url, sizeof(ws->url) - 1);
    strncpy(ws->token, token, sizeof(ws->token) - 1);
    strncpy(ws->device_id, device_id, sizeof(ws->device_id) - 1);
    strncpy(ws->client_id, client_id, sizeof(ws->client_id) - 1);

    struct lws_client_connect_info ccinfo;
    memset(&ccinfo, 0, sizeof(ccinfo));
    ccinfo.context = ws->context;
    ccinfo.address = "api.tenclass.net";
    ccinfo.port = 443;
    ccinfo.path = "/xiaozhi/v1/";
    ccinfo.host = "api.tenclass.net";
    ccinfo.origin = "api.tenclass.net";
    ccinfo.ssl_connection = LCCSCF_USE_SSL | LCCSCF_SKIP_SERVER_CERT_HOSTNAME_CHECK | LCCSCF_ALLOW_SELFSIGNED;
    ccinfo.protocol = "xiaozhi-protocol";
    ccinfo.pwsi = &ws->wsi;

    ws->state = WS_STATE_CONNECTING;
    return lws_client_connect_via_info(&ccinfo) ? 0 : -1;
}

int xiaozhi_ws_send_text(xiaozhi_ws_t *ws, const char *text)
{
    if (!ws || !ws->wsi || ws->state < WS_STATE_CONNECTED || !text)
        return -1;

    WS_LOCK(ws);
    size_t len = strlen(text);
    int next = (ws->tx_tail + 1) % WS_TX_QUEUE_SIZE;

    if (next == ws->tx_head) {
        if (ws->tx_queue[ws->tx_head].data) {
            free(ws->tx_queue[ws->tx_head].data);
            ws->tx_queue[ws->tx_head].data = NULL;
        }
        ws->tx_head = (ws->tx_head + 1) % WS_TX_QUEUE_SIZE;
    }

    ws->tx_queue[ws->tx_tail].data = (uint8_t *)malloc(len + 1);
    if (!ws->tx_queue[ws->tx_tail].data) {
        WS_UNLOCK(ws);
        return -1;
    }
    memcpy(ws->tx_queue[ws->tx_tail].data, text, len + 1);
    ws->tx_queue[ws->tx_tail].len = len;
    ws->tx_queue[ws->tx_tail].is_binary = 0;
    ws->tx_tail = (ws->tx_tail + 1) % WS_TX_QUEUE_SIZE;
    WS_UNLOCK(ws);

    lws_cancel_service(ws->context);
    return (int)len;
}

int xiaozhi_ws_send_binary(xiaozhi_ws_t *ws, const uint8_t *data, size_t len)
{
    if (!ws || !ws->wsi || ws->state < WS_STATE_CONNECTED || !data)
        return -1;

    WS_LOCK(ws);
    int next = (ws->tx_tail + 1) % WS_TX_QUEUE_SIZE;
    if (next == ws->tx_head) {
        WS_UNLOCK(ws);
        return -1;
    }
    ws->tx_queue[ws->tx_tail].data = (uint8_t *)malloc(len);
    if (!ws->tx_queue[ws->tx_tail].data) {
        WS_UNLOCK(ws);
        return -1;
    }
    memcpy(ws->tx_queue[ws->tx_tail].data, data, len);
    ws->tx_queue[ws->tx_tail].len = len;
    ws->tx_queue[ws->tx_tail].is_binary = 1;
    ws->tx_tail = next;
    WS_UNLOCK(ws);

    lws_cancel_service(ws->context);
    return (int)len;
}

int xiaozhi_ws_send_ping(xiaozhi_ws_t *ws)
{
    if (!ws || !ws->wsi || ws->state < WS_STATE_CONNECTED)
        return -1;

    WS_LOCK(ws);
    int next = (ws->tx_tail + 1) % WS_TX_QUEUE_SIZE;
    if (next == ws->tx_head) {
        WS_UNLOCK(ws);
        return -1;
    }
    ws->tx_queue[ws->tx_tail].data = NULL;
    ws->tx_queue[ws->tx_tail].len = 0;
    ws->tx_queue[ws->tx_tail].is_binary = 2; /* LWS_WRITE_PING */
    ws->tx_tail = next;
    WS_UNLOCK(ws);

    lws_cancel_service(ws->context);
    return 0;
}

void xiaozhi_ws_service(xiaozhi_ws_t *ws)
{
    if (!ws || !ws->context)
        return;

    if (ws->wsi && ws->state >= WS_STATE_CONNECTED)
    {
        time_t now = time(NULL);
        if ((now - ws->last_ping_time) >= 20) {
            xiaozhi_ws_send_ping(ws);
            ws->last_ping_time = now;
        }

        extern time_t g_wait_response_time;
        extern int g_last_elapsed;
        if (g_wait_response_time > 0)
        {
            int elapsed = (int)(now - g_wait_response_time);
            if (elapsed != g_last_elapsed && elapsed <= 5) {
                printf("[WS] 等待云端响应: %d 秒\n", elapsed);
                g_last_elapsed = elapsed;
            }
            if (elapsed >= 5) {
                printf("[WS] 服务器 5 秒未响应(未说话或空语音)，释放音频焦点并恢复待机\n");
                g_wait_response_time = 0;
                g_last_elapsed = -1;
                extern xiaozhi_client_t *g_client_instance;
                if (g_client_instance)
                    xiaozhi_audio_abort_and_release_focus(g_client_instance, "没听到声音，已恢复待机");
            }
        }
    }

    lws_service(ws->context, 10);
}

void xiaozhi_ws_destroy(xiaozhi_ws_t *ws)
{
    if (!ws)
        return;
    xiaozhi_ws_flush_queue(ws);
    if (ws->rx_frag_buf) {
        free(ws->rx_frag_buf);
        ws->rx_frag_buf = NULL;
    }
    if (ws->context) {
        lws_context_destroy(ws->context);
        ws->context = NULL;
    }
    pthread_mutex_destroy(&ws->tx_mutex);
}

void xiaozhi_ws_flush_queue(xiaozhi_ws_t *ws)
{
    if (!ws)
        return;
    WS_LOCK(ws);
    for (int i = ws->tx_head; i != ws->tx_tail; i = (i + 1) % WS_TX_QUEUE_SIZE) {
        if (ws->tx_queue[i].data) {
            free(ws->tx_queue[i].data);
            ws->tx_queue[i].data = NULL;
        }
        ws->tx_queue[i].len = 0;
    }
    ws->tx_head = 0;
    ws->tx_tail = 0;
    WS_UNLOCK(ws);
}
