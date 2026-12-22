#include "xiaozhi_ws.h"
#include "ws_buffers.hpp"
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

using speaker::Kind;
using Clock = std::chrono::steady_clock;

struct WsTransport {
    lws_context *context = nullptr;
    lws *wsi = nullptr;
    std::atomic<ws_state_t> state{WS_STATE_DISCONNECTED};
    std::mutex mutex;
    speaker::Outbox<16, LWS_PRE> out;
    speaker::Incoming in;
    char url[256]{}, path[256]{}, token[256]{}, device_id[32]{}, client_id[64]{};
    unsigned failures = 0;
    Clock::time_point retry{}, nextPing{};

    ~WsTransport() {
        if (context) lws_context_destroy(context);
    }
    bool connected() const {
        const auto s = state.load();
        return s == WS_STATE_CONNECTED || s == WS_STATE_HELLO_SENT || s == WS_STATE_READY;
    }
    void failed(xiaozhi_ws_t *ws) {
        {
            std::lock_guard lock(mutex);
            if (state == WS_STATE_ERROR || state == WS_STATE_DISCONNECTED) return;
            state = WS_STATE_ERROR;
            wsi = nullptr;
            out.clear();
        }
        in.reset();
        const int delay = speaker::retryDelay(++failures);
        retry = Clock::now() + std::chrono::milliseconds(delay);
        std::printf("[WS] reconnect in %d ms\n", delay);
        if (ws->on_state) ws->on_state(WS_STATE_ERROR);
    }
};

static int callback(lws *wsi, lws_callback_reasons reason, void *, void *in, size_t len)
{
    if (!wsi) return 0;
    auto *ws = static_cast<xiaozhi_ws_t *>(lws_context_user(lws_get_context(wsi)));
    if (!ws || !ws->transport) return 0;
    auto &net = *ws->transport;
    if (reason == LWS_CALLBACK_EVENT_WAIT_CANCELLED) {
        if (net.wsi && net.connected()) lws_callback_on_writable(net.wsi);
        return 0;
    }
    if (wsi != net.wsi) return 0;
    switch (reason) {
    case LWS_CALLBACK_CLIENT_APPEND_HANDSHAKE_HEADER:
    {
        unsigned char **p = (unsigned char **)in;
        unsigned char *end = (*p) + len;
        char token_value[512];

        snprintf(token_value, sizeof(token_value), "Bearer %s", net.token);
        if (lws_add_http_header_by_token(wsi, WSI_TOKEN_HTTP_AUTHORIZATION,
                                         (unsigned char *)token_value, (int)strlen(token_value), p, end))
            return -1;
        if (lws_add_http_header_by_name(wsi, (unsigned char *)"Protocol-Version:",
                                        (unsigned char *)"1", 1, p, end))
            return -1;
        if (lws_add_http_header_by_name(wsi, (unsigned char *)"Device-Id:",
                                        (unsigned char *)net.device_id, (int)strlen(net.device_id), p, end))
            return -1;
        if (lws_add_http_header_by_name(wsi, (unsigned char *)"Client-Id:",
                                        (unsigned char *)net.client_id, (int)strlen(net.client_id), p, end))
            return -1;
        break;
    }

    case LWS_CALLBACK_CLIENT_ESTABLISHED:
        net.state = WS_STATE_CONNECTED;
        if (ws->on_state) ws->on_state(WS_STATE_CONNECTED);
        if (net.state != WS_STATE_HELLO_SENT) return -1;
        lws_set_timer_usecs(wsi, 10000000);
        break;
    case LWS_CALLBACK_TIMER:
        if (net.state != WS_STATE_READY) return -1;
        if (Clock::now() >= net.nextPing) {
            xiaozhi_ws_send_ping(ws);
            net.nextPing = Clock::now() + std::chrono::seconds(20);
        }
        // Recent lws versions ignore the service timeout. Keep dialogue deadlines
        // moving even when the peer sends nothing between heartbeats.
        lws_set_timer_usecs(wsi, 100000);
        break;
    case LWS_CALLBACK_CLIENT_RECEIVE:
        net.in.receive(lws_frame_is_binary(wsi),
                       lws_is_final_fragment(wsi) && !lws_remaining_packet_payload(wsi),
                       in, len, [ws](bool audio, const uint8_t *data, size_t size) {
            if (audio) {
                if (ws->on_binary) ws->on_binary(data, size);
            } else if (ws->on_text) ws->on_text(reinterpret_cast<const char *>(data), size);
        });
        break;
    case LWS_CALLBACK_CLIENT_WRITEABLE: {
        std::unique_lock lock(net.mutex);
        auto frame = net.out.pop();
        bool more = !net.out.empty();
        lock.unlock();
        if (!frame.bytes) break;
        if (frame.stale(Clock::now())) {
            fprintf(stderr, "[WS] stale audio, restarting session\n");
            return -1;
        }
        auto mode = frame.kind == Kind::Audio ? LWS_WRITE_BINARY :
                    frame.kind == Kind::Ping ? LWS_WRITE_PING : LWS_WRITE_TEXT;
        const int n = lws_write(wsi, frame.bytes.get() + LWS_PRE, frame.length, mode);
        if (n < 0 || static_cast<size_t>(n) < frame.length) return -1;
        if (more) lws_callback_on_writable(wsi);
        break;
    }
    case LWS_CALLBACK_CLIENT_CLOSED:
    case LWS_CALLBACK_CLIENT_CONNECTION_ERROR:
    case LWS_CALLBACK_WSI_DESTROY:
        net.failed(ws);
        break;
    default: break;
    }
    return 0;
}

ws_state_t xiaozhi_ws_state(const xiaozhi_ws_t *ws)
{
    return ws && ws->transport ? ws->transport->state.load() : WS_STATE_DISCONNECTED;
}

void xiaozhi_ws_hello_sent(xiaozhi_ws_t *ws)
{
    if (xiaozhi_ws_state(ws) == WS_STATE_CONNECTED)
        ws->transport->state = WS_STATE_HELLO_SENT;
}

void xiaozhi_ws_ready(xiaozhi_ws_t *ws)
{
    auto &net = *ws->transport;
    if (net.state != WS_STATE_HELLO_SENT) return;
    net.failures = 0;
    net.state = WS_STATE_READY;
    net.nextPing = Clock::now() + std::chrono::seconds(20);
    lws_set_timer_usecs(net.wsi, 100000);
}

int xiaozhi_ws_init(xiaozhi_ws_t *ws)
{
    if (!ws) return -1;
    *ws = {};
    static const lws_protocols protocols[] = {
        {"xiaozhi-protocol", callback, 0, 16384}, {}
    };
    std::unique_ptr<WsTransport> net(new (std::nothrow) WsTransport);
    if (!net) return -1;
    lws_context_creation_info info{};
    info.user = ws;
    info.port = CONTEXT_PORT_NO_LISTEN;
    info.protocols = protocols;
    info.gid = info.uid = -1;
    info.options = LWS_SERVER_OPTION_DO_SSL_GLOBAL_INIT;
    info.client_ssl_ca_filepath = "/etc/ssl/certs/ca-certificates.crt";
    net->context = lws_create_context(&info);
    if (!net->context) return -1;
    ws->transport = net.release();
    return 0;
}

int xiaozhi_ws_connect(xiaozhi_ws_t *ws, const char *url, const char *token,
                       const char *device_id, const char *client_id)
{
    if (!ws || !ws->transport || !url || !token || !device_id || !client_id) return -1;
    auto &net = *ws->transport;
    if (net.wsi || strlen(url) >= sizeof(net.url) || strlen(token) >= sizeof(net.token) ||
        strlen(device_id) >= sizeof(net.device_id) || strlen(client_id) >= sizeof(net.client_id))
        return -1;
    strcpy(net.url, url);
    const char *scheme, *host, *path;
    lws_client_connect_info ccinfo{};
    if (lws_parse_uri(net.url, &scheme, &host, &ccinfo.port, &path) ||
        strcmp(scheme, "wss") || !host || !*host) return -1;
    snprintf(net.path, sizeof(net.path), "/%s", path ? path : "");
    strcpy(net.token, token);
    strcpy(net.device_id, device_id);
    strcpy(net.client_id, client_id);
    ccinfo.context = net.context;
    ccinfo.address = ccinfo.host = ccinfo.origin = host;
    ccinfo.path = net.path;
    ccinfo.ssl_connection = LCCSCF_USE_SSL;
    ccinfo.protocol = "xiaozhi-protocol";
    ccinfo.pwsi = &net.wsi;
    net.state = WS_STATE_CONNECTING;
    if (!lws_client_connect_via_info(&ccinfo)) {
        net.failed(ws);
        return -1;
    }
    return 0;
}

static int enqueue(xiaozhi_ws_t *ws, Kind kind, const void *data, size_t len, bool readyOnly = false)
{
    if (!ws || !ws->transport) return -1;
    auto &net = *ws->transport;
    {
        std::lock_guard lock(net.mutex);
        if (!net.connected() || ((readyOnly || kind == Kind::Audio) && net.state != WS_STATE_READY) ||
            !net.out.push(kind, data, len)) return -1;
    }
    lws_cancel_service(net.context);
    return static_cast<int>(len);
}

int xiaozhi_ws_send_text(xiaozhi_ws_t *ws, const char *text)
{
    return text ? enqueue(ws, Kind::Text, text, strlen(text)) : -1;
}

int xiaozhi_ws_send_binary(xiaozhi_ws_t *ws, const uint8_t *data, size_t len)
{
    return data && len ? enqueue(ws, Kind::Audio, data, len) : -1;
}

int xiaozhi_ws_send_ping(xiaozhi_ws_t *ws)
{
    return enqueue(ws, Kind::Ping, nullptr, 0);
}

void xiaozhi_ws_service(xiaozhi_ws_t *ws)
{
    if (!ws || !ws->transport) return;
    auto &net = *ws->transport;
    if (net.state == WS_STATE_ERROR) {
        if (Clock::now() >= net.retry) net.state = WS_STATE_DISCONNECTED;
        else std::this_thread::sleep_for(std::chrono::milliseconds(20));
        return;
    }
    if (net.state != WS_STATE_DISCONNECTED) lws_service(net.context, 10);
}

void xiaozhi_ws_destroy(xiaozhi_ws_t *ws)
{
    if (!ws) return;
    delete std::exchange(ws->transport, nullptr);
}

int xiaozhi_ws_send_control(xiaozhi_ws_t *ws, const char *text)
{
    return text ? enqueue(ws, Kind::Text, text, strlen(text), true) : -1;
}

void xiaozhi_ws_wake(xiaozhi_ws_t *ws)
{
    if (ws && ws->transport) lws_cancel_service(ws->transport->context);
}

void xiaozhi_ws_discard_audio(xiaozhi_ws_t *ws)
{
    if (!ws || !ws->transport) return;
    auto &net = *ws->transport;
    std::lock_guard lock(net.mutex);
    net.out.discardAudio();
}
