/**
 * @file hal_stub.c
 * @brief HAL 硬件控制实现 - 供 app_ai 端侧 MCP / IoT 直接调用
 */

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_AUDIO_CMD_LEN 200

int em_get_audio_vol(void)
{
    char output[MAX_AUDIO_CMD_LEN];
    int volume = 0;
    FILE *fp = popen("amixer -D hw:audiocodec cget name='DAC volume'", "r");
    if (!fp)
        return 75;

    while (fgets(output, sizeof(output), fp) != NULL) {
        char *volume_str = strstr(output, " values=");
        if (volume_str) {
            char *comma = strchr(volume_str, ',');
            volume = comma ? atoi(comma + 1) : atoi(volume_str + 8);
        }
    }
    pclose(fp);
    int pct = (volume * 100) / 160;
    return pct > 100 ? 100 : (pct < 0 ? 0 : pct);
}

int em_set_audio_vol(int vol)
{
    char cmd[MAX_AUDIO_CMD_LEN];
    if (vol < 0) vol = 0;
    if (vol > 100) vol = 100;
    /* 0~100 映射到 0~160 (上限留余量防 T113 功放削波失真) */
    int raw = 160 * vol / 100;
    snprintf(cmd, sizeof(cmd), "amixer -D hw:audiocodec cset name='DAC volume' 0,%d >/dev/null 2>&1", raw);
    int ret = system(cmd);
    printf("[HAL] set_audio_vol %d%% (raw=%d, ret=%d)\n", vol, raw, ret);
    return 0;
}

/* POSIX 直写 sysfs 背光，避免在多线程语音进程中 fork shell */
void em_hal_brightness_set_value(int value)
{
    if (value < 5) value = 5; /* 保底最低亮度防止误操作全黑屏 */
    if (value > 100) value = 100;
    int raw = 200 * value / 100;
    int fd = open("/sys/class/backlight/backlight/brightness", O_WRONLY | O_CLOEXEC);
    if (fd >= 0) {
        char buf[16];
        int n = snprintf(buf, sizeof(buf), "%d", raw);
        (void)write(fd, buf, (size_t)n);
        close(fd);
    }
    printf("[HAL] set_brightness %d%% (raw=%d)\n", value, raw);
}
