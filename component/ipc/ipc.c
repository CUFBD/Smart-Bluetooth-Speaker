#include "ipc.h"

#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

static int g_sock = -1;
static xz_ep_t g_self = XZ_EP_NONE;
static pthread_mutex_t g_tx_lock = PTHREAD_MUTEX_INITIALIZER;

static const char *ep_to_path(xz_ep_t ep)
{
    switch (ep) {
    case XZ_EP_UI: return XZ_SOCK_UI;
    case XZ_EP_AI: return XZ_SOCK_AI;
    case XZ_EP_BT: return XZ_SOCK_BT;
    default:       return NULL;
    }
}

int xz_ipc_init(xz_ep_t self_ep)
{
    const char *path = ep_to_path(self_ep);
    if (!path)
        return -1;
    if (g_sock >= 0)
        return 0;

    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (fd < 0) {
        perror("[IPC] socket");
        return -1;
    }

    int buf_sz = 64 * 1024;
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &buf_sz, sizeof(buf_sz));
    (void)setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &buf_sz, sizeof(buf_sz));

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

    unlink(path);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("[IPC] bind");
        close(fd);
        return -1;
    }

    g_sock = fd;
    g_self = self_ep;
    printf("[IPC] Bound %s (fd=%d)\n", path, fd);
    return 0;
}

void xz_ipc_destroy(void)
{
    if (g_sock >= 0) {
        close(g_sock);
        g_sock = -1;
    }
    const char *path = ep_to_path(g_self);
    if (path)
        unlink(path);
    g_self = XZ_EP_NONE;
}

int xz_ipc_fd(void)
{
    return g_sock;
}

int xz_ipc_send(xz_ep_t dst, const xz_ipc_msg_t *msg)
{
    const char *path = ep_to_path(dst);
    if (g_sock < 0 || !path || !msg)
        return -1;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

    xz_ipc_msg_t copy = *msg;
    copy.sender = (uint32_t)g_self;

    pthread_mutex_lock(&g_tx_lock);
    ssize_t n = sendto(g_sock, &copy, sizeof(copy), MSG_DONTWAIT | MSG_NOSIGNAL,
                       (const struct sockaddr *)&addr, sizeof(addr));
    pthread_mutex_unlock(&g_tx_lock);

    if (n < 0) {
        if (errno == ENOENT || errno == ECONNREFUSED || errno == EAGAIN || errno == EWOULDBLOCK)
            return 0; /* 对端未启动或瞬时忙，静默忽略不阻塞实时链路 */
        return -1;
    }
    return 1;
}

void xz_ipc_broadcast_others(const xz_ipc_msg_t *msg)
{
    for (int ep = XZ_EP_UI; ep <= XZ_EP_BT; ep++) {
        if ((xz_ep_t)ep != g_self)
            (void)xz_ipc_send((xz_ep_t)ep, msg);
    }
}

int xz_ipc_recv(xz_ipc_msg_t *out)
{
    if (g_sock < 0 || !out)
        return -1;
    ssize_t n = recvfrom(g_sock, out, sizeof(*out), MSG_DONTWAIT, NULL, NULL);
    if (n == (ssize_t)sizeof(*out))
        return 1;
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return 0;
    return -1;
}

int xz_ipc_poll_recv(xz_ipc_msg_t *out, int timeout_ms)
{
    if (g_sock < 0 || !out)
        return -1;
    struct pollfd pfd = { .fd = g_sock, .events = POLLIN, .revents = 0 };
    int r = poll(&pfd, 1, timeout_ms);
    if (r > 0 && (pfd.revents & POLLIN))
        return xz_ipc_recv(out);
    return 0;
}

void xz_ipc_request_sync(void)
{
    xz_ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = IPC_SYS_SYNC_REQ;
    xz_ipc_broadcast_others(&msg);
}

void xz_ipc_send_bt_cmd(xz_bt_cmd_t cmd)
{
    xz_ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = IPC_BT_CMD;
    msg.arg1 = (int32_t)cmd;
    (void)xz_ipc_send(XZ_EP_BT, &msg);
}

/* ======== AI 进程兼容便捷封装 ======== */
int ipc_init(void)
{
    int r = xz_ipc_init(XZ_EP_AI);
    if (r == 0)
        xz_ipc_request_sync();
    return r;
}

void ipc_destroy(void)
{
    xz_ipc_destroy();
}

static void send_ai_text(xz_ai_text_sub_t sub, const char *text)
{
    if (!text)
        return;
    xz_ipc_msg_t msg;
    memset(&msg, 0, sizeof(msg));
    msg.type = IPC_AI_TEXT;
    msg.seq = (uint32_t)sub;
    snprintf(msg.text, sizeof(msg.text), "%s", text);
    (void)xz_ipc_send(XZ_EP_UI, &msg);
}

void ipc_send_status_to_ui(const char *status)
{
    send_ai_text(AI_TEXT_STATUS, status);
}

void ipc_send_asr_result_to_ui(const char *text)
{
    send_ai_text(AI_TEXT_ASR, text);
}

void ipc_send_llm_reply_to_ui(const char *text, const char *emotion)
{
    (void)emotion;
    send_ai_text(AI_TEXT_LLM, text);
}
