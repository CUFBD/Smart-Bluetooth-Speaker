/* Linux 主机实验。直接使用项目 IPC 实现，端点只存在于私有实验目录。 */
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../component/ipc/ipc.h"
#undef XZ_SOCK_UI
#undef XZ_SOCK_BT
#undef XZ_SOCK_AI
#define XZ_SOCK_UI "./ui.sock"
#define XZ_SOCK_BT "./bt.sock"
#define XZ_SOCK_AI "./ai.sock"
#include "../component/ipc/ipc.c"

/* 只用管道传递“可以开始”的通知。暂停命令仍走项目的 Unix 域套接字。 */
static int receiver(int ready)
{
    if (xz_ipc_init(XZ_EP_BT) != 0)
        return 1;
    if (write(ready, "R", 1) != 1) {
        xz_ipc_destroy();
        return 1;
    }
    close(ready);
    xz_ipc_msg_t msg = {0};
    int rc = xz_ipc_poll_recv(&msg, 2000);
    printf("[BT pid=%ld] recv=%d sender=%u type=%u arg1=%d\n",
           (long)getpid(), rc, msg.sender, msg.type, msg.arg1);
    xz_ipc_destroy();
    return !(rc == 1 && msg.sender == XZ_EP_UI &&
             msg.type == IPC_BT_CMD && msg.arg1 == BT_CMD_PAUSE);
}

static int send_pause(const char *phase, int expected)
{
    if (xz_ipc_init(XZ_EP_UI) != 0)
        return 1;
    xz_ipc_msg_t cmd = {.type = IPC_BT_CMD, .arg1 = BT_CMD_PAUSE};
    int rc = xz_ipc_send(XZ_EP_BT, &cmd);
    printf("[UI pid=%ld] %s: send=%d (expected %d)\n",
           (long)getpid(), phase, rc, expected);
    xz_ipc_destroy();
    return rc != expected;
}

static int experiment(void)
{
    /* 先销毁 UI 端点再 fork，避免两个进程继承同一个 g_sock。 */
    if (send_pause("before BT starts", 0))
        return 1;
    int ready[2];
    if (pipe(ready) != 0)
        return 1;
    pid_t child = fork();
    if (child < 0)
        return 1;
    if (child == 0) {
        close(ready[0]);
        _exit(receiver(ready[1]));
    }
    close(ready[1]);
    char signal_byte;
    int failed = read(ready[0], &signal_byte, 1) != 1;
    close(ready[0]);
    if (!failed)
        failed = send_pause("BT bound", 1);
    int status;
    if (waitpid(child, &status, 0) != child || !WIFEXITED(status) || WEXITSTATUS(status))
        return 1;
    return failed || send_pause("after BT exits", 0);
}

int main(void)
{
    setbuf(stdout, NULL);
    char dir[] = "/tmp/xz-ipc-lab-XXXXXX";
    if (!mkdtemp(dir) || chdir(dir) != 0) {
        perror("private directory");
        return 1;
    }
    int failed = experiment();
    if (chdir("/") != 0 || rmdir(dir) != 0) {
        perror("cleanup");
        return 1;
    }
    puts(failed ? "FAIL" : "PASS");
    return failed;
}
