// xiaozhi_config.c

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <time.h>
#include <sys/stat.h>
#include "xiaozhi_config.h"

#define CONFIG_PATH "/etc/xiaozhi.cfg"

// 配置缓存
static char g_uuid[128] = {0};
static char g_token[512] = {0};
static char g_device_id[32] = {0};
static int g_loaded = 0;

// 从MAC地址生成固定的UUID
static void generate_uuid_from_mac(char *uuid, size_t size, const char *mac)
{
    char mac_clean[18];
    strncpy(mac_clean, mac, sizeof(mac_clean) - 1);
    mac_clean[sizeof(mac_clean) - 1] = '\0';

    // 替换冒号为横线
    for (int i = 0; mac_clean[i]; i++) {
        if (mac_clean[i] == ':') mac_clean[i] = '-';
    }

    snprintf(uuid, size, "device-%s", mac_clean);
}

// 加载配置文件
static void load_config(void)
{
    if (g_loaded) return;
    g_loaded = 1;

    FILE *fp = fopen(CONFIG_PATH, "r");
    if (!fp) return;

    char line[512];
    while (fgets(line, sizeof(line), fp)) {
        // 跳过注释和空行
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;

        // 解析 key=value
        char *eq = strchr(line, '=');
        if (!eq) continue;

        *eq = '\0';
        char *key = line;
        char *value = eq + 1;

        // 去除尾部换行
        char *nl = strchr(value, '\n');
        if (nl) *nl = '\0';
        nl = strchr(value, '\r');
        if (nl) *nl = '\0';

        if (strcmp(key, "uuid") == 0) {
            strncpy(g_uuid, value, sizeof(g_uuid) - 1);
        } else if (strcmp(key, "token") == 0) {
            strncpy(g_token, value, sizeof(g_token) - 1);
        } else if (strcmp(key, "device_id") == 0) {
            strncpy(g_device_id, value, sizeof(g_device_id) - 1);
        }
    }
    fclose(fp);
}

// 保存配置文件
static int save_config(void)
{
    FILE *fp = fopen(CONFIG_PATH, "w");
    if (!fp) {
        printf("[Config] Failed to open %s for writing\n", CONFIG_PATH);
        return -1;
    }

    fprintf(fp, "# XiaoZhi AI Configuration\n");
    fprintf(fp, "uuid=%s\n", g_uuid);
    fprintf(fp, "token=%s\n", g_token);
    fprintf(fp, "device_id=%s\n", g_device_id);

    fclose(fp);
    printf("[Config] Saved to %s\n", CONFIG_PATH);
    return 0;
}

// 初始化配置文件
int xiaozhi_config_init(void)
{
    load_config();
    return 0;
}

// 获取或创建UUID
int xiaozhi_config_get_uuid(char *uuid, size_t size, const char *mac)
{
    load_config();

    if (strlen(g_uuid) > 0) {
        strncpy(uuid, g_uuid, size - 1);
        uuid[size - 1] = '\0';
        printf("[Config] Loaded UUID: %s\n", uuid);
        return 0;
    }

    // 生成新UUID
    if (mac && strlen(mac) > 0) {
        generate_uuid_from_mac(g_uuid, sizeof(g_uuid), mac);
    } else {
        // 使用时间戳生成
        srand((unsigned int)time(NULL));
        snprintf(g_uuid, sizeof(g_uuid), "device-%08x", rand());
    }

    strncpy(uuid, g_uuid, size - 1);
    uuid[size - 1] = '\0';
    printf("[Config] Generated UUID: %s\n", uuid);

    save_config();
    return 0;
}

// 保存Token
int xiaozhi_config_save_token(const char *token)
{
    if (!token) return -1;
    strncpy(g_token, token, sizeof(g_token) - 1);
    g_token[sizeof(g_token) - 1] = '\0';
    return save_config();
}

// 获取Token
int xiaozhi_config_get_token(char *token, size_t size)
{
    load_config();
    if (strlen(g_token) == 0) return -1;
    strncpy(token, g_token, size - 1);
    token[size - 1] = '\0';
    return 0;
}

// 保存Device-Id
int xiaozhi_config_save_device_id(const char *device_id)
{
    if (!device_id) return -1;
    strncpy(g_device_id, device_id, sizeof(g_device_id) - 1);
    g_device_id[sizeof(g_device_id) - 1] = '\0';
    return save_config();
}

// 获取Device-Id
int xiaozhi_config_get_device_id(char *device_id, size_t size)
{
    load_config();
    if (strlen(g_device_id) == 0) return -1;
    strncpy(device_id, g_device_id, size - 1);
    device_id[size - 1] = '\0';
    return 0;
}

// 通用保存函数
int xiaozhi_config_save(const char *key, const char *value)
{
    if (!key || !value) return -1;

    if (strcmp(key, "uuid") == 0) {
        strncpy(g_uuid, value, sizeof(g_uuid) - 1);
    } else if (strcmp(key, "token") == 0) {
        strncpy(g_token, value, sizeof(g_token) - 1);
    } else if (strcmp(key, "device_id") == 0) {
        strncpy(g_device_id, value, sizeof(g_device_id) - 1);
    }

    return save_config();
}
