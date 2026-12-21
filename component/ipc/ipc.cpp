#include "ipc.h"

#include <errno.h>
#include <poll.h>
#include "unique_fd.hpp"
#include <mutex>
#include <optional>
#include <sys/stat.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace {
static const char *ep_to_path(xz_ep_t ep)
{
    switch (ep) {
    case XZ_EP_UI: return XZ_SOCK_UI;
    case XZ_EP_AI: return XZ_SOCK_AI;
    case XZ_EP_BT: return XZ_SOCK_BT;
    default:       return NULL;
    }
}

bool same_socket(const char *path, const struct stat &owner)
{
    struct stat st{};
    return lstat(path, &st) == 0 && S_ISSOCK(st.st_mode) &&
           st.st_dev == owner.st_dev && st.st_ino == owner.st_ino;
}

struct Endpoint {
    xz_ep_t self;
    UniqueFd fd{socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0)};
    struct stat owner{};

    explicit Endpoint(xz_ep_t ep) : self(ep) {}
    ~Endpoint()
    {
        const char *path = ep_to_path(self);
        if (S_ISSOCK(owner.st_mode) && same_socket(path, owner))
            unlink(path);
    }

    bool start()
    {
        if (fd.get() < 0) return false;
        int size = 64 * 1024;
        setsockopt(fd.get(), SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
        setsockopt(fd.get(), SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
        const char *path = ep_to_path(self);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);
        auto *sa = reinterpret_cast<sockaddr *>(&addr);
        if (bind(fd.get(), sa, sizeof(addr)) < 0) {
            // Only reclaim a dead socket. Never unlink a live listener or a regular file.
            struct stat old{};
            if (errno != EADDRINUSE || lstat(path, &old) || !S_ISSOCK(old.st_mode) ||
                old.st_uid != geteuid() || connect(fd.get(), sa, sizeof(addr)) == 0 ||
                errno != ECONNREFUSED || !same_socket(path, old) || unlink(path) ||
                bind(fd.get(), sa, sizeof(addr)))
                return false;
        }
        return lstat(path, &owner) == 0 && S_ISSOCK(owner.st_mode);
    }
};

std::mutex gate;
std::optional<Endpoint> endpoint;
} // namespace

int xz_ipc_init(xz_ep_t self_ep)
{
    std::lock_guard lock(gate);
    if (!ep_to_path(self_ep)) return -1;
    if (endpoint) return endpoint->self == self_ep ? 0 : -1;
    if (!endpoint.emplace(self_ep).start()) {
        endpoint.reset();
        return -1;
    }
    printf("[IPC] Bound %s (fd=%d)\n", ep_to_path(self_ep), endpoint->fd.get());
    return 0;
}

void xz_ipc_destroy(void)
{
    std::lock_guard lock(gate);
    endpoint.reset();
}

int xz_ipc_fd(void)
{
    std::lock_guard lock(gate);
    return endpoint ? endpoint->fd.get() : -1;
}

int xz_ipc_send(xz_ep_t dst, const xz_ipc_msg_t *msg)
{
    const char *path = ep_to_path(dst);
    std::lock_guard lock(gate);
    if (!endpoint || !path || !msg)
        return -1;

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, path, sizeof(addr.sun_path) - 1);

    xz_ipc_msg_t copy = *msg;
    copy.sender = (uint32_t)endpoint->self;

    ssize_t n = sendto(endpoint->fd.get(), &copy, sizeof(copy), MSG_DONTWAIT | MSG_NOSIGNAL,
                       (const struct sockaddr *)&addr, sizeof(addr));

    if (n < 0) {
        if (errno == ENOENT || errno == ECONNREFUSED || errno == EAGAIN || errno == EWOULDBLOCK)
            return 0; /* 对端未启动或瞬时忙，静默忽略不阻塞实时链路 */
        return -1;
    }
    return 1;
}

void xz_ipc_broadcast_others(const xz_ipc_msg_t *msg)
{
    std::unique_lock lock(gate);
    if (!endpoint) return;
    const auto self = endpoint->self;
    lock.unlock();
    for (int ep = XZ_EP_UI; ep <= XZ_EP_BT; ep++) {
        if ((xz_ep_t)ep != self)
            (void)xz_ipc_send((xz_ep_t)ep, msg);
    }
}

int xz_ipc_recv(xz_ipc_msg_t *out)
{
    const int fd = xz_ipc_fd();
    if (fd < 0 || !out)
        return -1;
    ssize_t n = recvfrom(fd, out, sizeof(*out), MSG_DONTWAIT | MSG_TRUNC, NULL, NULL);
    if (n == (ssize_t)sizeof(*out)) {
        out->text[sizeof(out->text)-1] = '\0';
        out->peer_name[sizeof(out->peer_name)-1] = '\0';
        out->artist[sizeof(out->artist)-1] = '\0';
        out->album[sizeof(out->album)-1] = '\0';
        return 1;
    }
    if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
        return 0;
    return -1;
}

int xz_ipc_poll_recv(xz_ipc_msg_t *out, int timeout_ms)
{
    const int fd = xz_ipc_fd();
    if (fd < 0 || !out)
        return -1;
    struct pollfd pfd = {fd, POLLIN, 0};
    int r = poll(&pfd, 1, timeout_ms);
    if (r < 0) return errno == EINTR ? 0 : -1;
    if (pfd.revents & (POLLERR | POLLNVAL | POLLHUP)) return -1;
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
