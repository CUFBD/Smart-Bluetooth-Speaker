#include <fcntl.h>
#include <execinfo.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/file.h>
#include <unistd.h>

#include "audio_player_async.h"
#include "device_data.h"
#include "font_conf.h"
#include "http_manager.h"
#include "lvgl.h"
#include "page_conf.h"
#include "utils.h"

extern void lv_port_disp_init(bool is_disp_orientation);
extern void lv_port_indev_init(void);
static uint32_t time_till_next = 1;

static void demo_crash_handler(int sig)
{
    char header[128];
    int hdr_len = snprintf(header, sizeof(header), "=== DEMO CRASH sig=%d ===\n", sig);
    int fd = open("/mnt/UDISK/demo-crash.log", O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (fd >= 0) {
        if (hdr_len > 0)
            (void)write(fd, header, (size_t)hdr_len);
        void *frames[32];
        int nframes = backtrace(frames, (int)(sizeof(frames) / sizeof(frames[0])));
        if (nframes > 0)
            backtrace_symbols_fd(frames, nframes, fd);
        fsync(fd);
        close(fd);
    }
    _exit(128 + sig);
}

static void install_demo_signal_handlers(void)
{
    /* 关键修复：adb shell 非交互式命令退出时会向后台子进程发送 SIGHUP，必须像 app_ai/app_bt 一样屏蔽！ */
    signal(SIGHUP,  SIG_IGN);
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTTOU, SIG_IGN);
    signal(SIGTTIN, SIG_IGN);
    signal(SIGSEGV, demo_crash_handler);
    signal(SIGABRT, demo_crash_handler);
    signal(SIGBUS,  demo_crash_handler);
    signal(SIGILL,  demo_crash_handler);
}

static int acquire_single_instance(void)
{
    int fd = open("/tmp/demo.lock", O_CREAT | O_RDWR | O_CLOEXEC, 0644);
    if (fd < 0)
        return -1;
    if (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        close(fd);
        return -1;
    }
    if (ftruncate(fd, 0) == 0)
        dprintf(fd, "%d\n", (int)getpid());
    return fd;
}

int main(void)
{
    /* 行缓冲输出，确保 /tmp/demo.log 实时落盘可见 */
    setvbuf(stdout, NULL, _IOLBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);

    system_signal_init();
    install_demo_signal_handlers();

    if (acquire_single_instance() < 0) {
        fprintf(stderr, "[UI] 已有 demo 实例在运行，本进程退出\n");
        return 0;
    }

    init_device_state();
    device_state_t *state = get_device_state();

    lv_init();
    lv_port_disp_init(state->is_disp_orientation);
    lv_port_indev_init();
    FONT_INIT();
    device_timer_init();
    init_async_audio_player();

#ifdef SIMULATOR_LINUX
    printf("[UI] Running in Linux simulator mode.\n");
#else
    printf("[UI] Running in T113 mode (BLE mesh polling disabled).\n");
    wpa_manager_open();
#endif

    ui_ipc_bus_init();

    http_request_create();
    init_page_smart_speaker();

    printf("[UI] Smart Speaker UI main loop running.\n");

    while (1) {
        time_till_next = lv_task_handler();
        uint32_t sleep_time = time_till_next > 10 ? 10 : (time_till_next == 0 ? 1 : time_till_next);
        usleep(sleep_time * 1000);
    }
    return 0;
}
