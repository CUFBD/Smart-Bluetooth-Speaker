#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <fcntl.h>
#include <arpa/inet.h>
#include "udp_portocol.h"

#define BROADCAST_ADDR "127.0.0.1" // 使用本地回环，更稳定

#define DEFAULT_DEST_PORT PORT_SOUND_TO_AI

int udp_sender_create(int port)
{
    (void)port; // port参数已废弃，发送端不需要绑定端口
    int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0)
    {
        perror("socket");
        return -1;
    }

    return sockfd;
}

int udp_receiver_create(int port)
{

    int sockfd = socket(AF_INET, SOCK_DGRAM, 0);
    if (sockfd < 0)
    {
        perror("socket");
        return -1;
    }

    int flags = fcntl(sockfd, F_GETFL, 0);
    fcntl(sockfd, F_SETFL, flags | O_NONBLOCK);
    // 允许端口复用
    int opt = 1;
    setsockopt(sockfd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    // 配置监听地址
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    addr.sin_addr.s_addr = INADDR_ANY;

    if (bind(sockfd, (struct sockaddr *)&addr, sizeof(addr)) < 0)
    {
        perror("bind");
        close(sockfd);
        return -1;
    }

    return sockfd;
}

int udp_send(int sockfd, const ipc_msg_t *msg)
{
    // 默认发送到 SOUND 进程
    return udp_send_to(sockfd, msg, DEFAULT_DEST_PORT);
}

int udp_send_to(int sockfd, const ipc_msg_t *msg, int dest_port)
{
    // 构建目标地址结构体
    struct sockaddr_in dest_addr;
    memset(&dest_addr, 0, sizeof(dest_addr));
    dest_addr.sin_family = AF_INET;
    dest_addr.sin_port = htons(dest_port); // 目标端口
    dest_addr.sin_addr.s_addr = inet_addr(BROADCAST_ADDR);

    return sendto(sockfd, msg, sizeof(ipc_msg_t), 0, (struct sockaddr *)&dest_addr, sizeof(dest_addr));
}

int udp_recv(int sockfd, ipc_msg_t *msg)
{
    // 准备源地址结构体（用于获取发送方地址）
    struct sockaddr_in src_addr;
    socklen_t addr_len = sizeof(src_addr);

    // 接收数据
    // src_addr会在返回时填充发送方的地址信息
    // 这在需要回复发送方时很有用（本场景未使用）
    return recvfrom(sockfd, msg, sizeof(ipc_msg_t), 0, (struct sockaddr *)&src_addr, &addr_len);
}