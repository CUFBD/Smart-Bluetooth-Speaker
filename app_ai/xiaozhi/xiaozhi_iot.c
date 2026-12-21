// xiaozhi_iot.c

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "xiaozhi_iot.h"

// HAL接口声明 (根据项目实际情况调整)
extern int em_set_audio_vol(int vol);
extern void em_hal_brightness_set_value(int value);

/**
 * @brief 创建扬声器描述符
 */
static cJSON *create_speaker_descriptor(void)
{
    cJSON *speaker = cJSON_CreateObject();
    cJSON_AddStringToObject(speaker, "name", "Speaker");
    cJSON_AddStringToObject(speaker, "description", "扬声器");

    cJSON *properties = cJSON_CreateObject();

    // 音量属性
    cJSON *volume = cJSON_CreateObject();
    cJSON_AddStringToObject(volume, "type", "number");
    cJSON_AddNumberToObject(volume, "min", 0);
    cJSON_AddNumberToObject(volume, "max", 100);
    cJSON_AddStringToObject(volume, "description", "音量");
    cJSON_AddItemToObject(properties, "volume", volume);

    cJSON_AddItemToObject(speaker, "properties", properties);

    return speaker;
}

/**
 * @brief 创建背光描述符
 */
static cJSON *create_backlight_descriptor(void)
{
    cJSON *backlight = cJSON_CreateObject();
    cJSON_AddStringToObject(backlight, "name", "Backlight");
    cJSON_AddStringToObject(backlight, "description", "背光");

    cJSON *properties = cJSON_CreateObject();

    // 亮度属性
    cJSON *brightness = cJSON_CreateObject();
    cJSON_AddStringToObject(brightness, "type", "number");
    cJSON_AddNumberToObject(brightness, "min", 0);
    cJSON_AddNumberToObject(brightness, "max", 100);
    cJSON_AddStringToObject(brightness, "description", "亮度");
    cJSON_AddItemToObject(properties, "brightness", brightness);

    cJSON_AddItemToObject(backlight, "properties", properties);

    return backlight;
}

/**
 * @brief 创建电池描述符
 */
static cJSON *create_battery_descriptor(void)
{
    cJSON *battery = cJSON_CreateObject();
    cJSON_AddStringToObject(battery, "name", "Battery");
    cJSON_AddStringToObject(battery, "description", "电池");

    cJSON *properties = cJSON_CreateObject();

    // 电量属性
    cJSON *level = cJSON_CreateObject();
    cJSON_AddStringToObject(level, "type", "number");
    cJSON_AddNumberToObject(level, "min", 0);
    cJSON_AddNumberToObject(level, "max", 100);
    cJSON_AddStringToObject(level, "description", "电量");
    cJSON_AddItemToObject(properties, "level", level);

    // 充电状态属性
    cJSON *charging = cJSON_CreateObject();
    cJSON_AddStringToObject(charging, "type", "boolean");
    cJSON_AddStringToObject(charging, "description", "充电状态");
    cJSON_AddItemToObject(properties, "charging", charging);

    cJSON_AddItemToObject(battery, "properties", properties);

    return battery;
}

/**
 * @brief 创建完整IoT描述符
 */
cJSON *xiaozhi_iot_create_descriptors(void)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "iot");

    cJSON *descriptors = cJSON_CreateArray();

    // 添加各设备描述符
    cJSON_AddItemToArray(descriptors, create_speaker_descriptor());
    cJSON_AddItemToArray(descriptors, create_backlight_descriptor());
    cJSON_AddItemToArray(descriptors, create_battery_descriptor());

    cJSON_AddItemToObject(root, "descriptors", descriptors);

    return root;
}

/**
 * @brief 处理IoT控制消息
 */
int xiaozhi_iot_handle_command(xiaozhi_iot_t *iot, cJSON *json)
{
    // 解析控制命令
    // 格式: {"type": "iot", "name": "Speaker", "params": {"volume": 50}}

    cJSON *name = cJSON_GetObjectItem(json, "name");
    cJSON *params = cJSON_GetObjectItem(json, "params");

    if (!name || !name->valuestring)
    {
        printf("[IoT] Missing device name\n");
        return -1;
    }

    const char *device_name = name->valuestring;
    printf("[IoT] Control command for: %s\n", device_name);

    // 调用设置回调
    if (iot && iot->on_set && params)
    {
        return iot->on_set(device_name, params);
    }

    // 默认处理
    if (strcmp(device_name, "Speaker") == 0)
    {
        cJSON *volume = cJSON_GetObjectItem(params, "volume");
        if (volume && cJSON_IsNumber(volume))
        {
            int vol = volume->valueint;
            printf("[IoT] Setting volume to %d\n", vol);
            // 调用HAL设置音量
            em_set_audio_vol(vol);
            return 0;
        }
    }
    else if (strcmp(device_name, "Backlight") == 0)
    {
        cJSON *brightness = cJSON_GetObjectItem(params, "brightness");
        if (brightness && cJSON_IsNumber(brightness))
        {
            int bri = brightness->valueint;
            printf("[IoT] Setting brightness to %d\n", bri);
            // 调用HAL设置亮度
            em_hal_brightness_set_value(bri);
            return 0;
        }
    }
    else if (strcmp(device_name, "Battery") == 0)
    {
        // 电池状态通常是只读的
        printf("[IoT] Battery is read-only\n");
    }

    return -1;
}

/**
 * @brief 获取电池电量
 */
int xiaozhi_iot_get_battery_level(void)
{
    // TODO: 需要实现电池HAL接口
    // 目前返回模拟值
    return 0;
}

/**
 * @brief 获取充电状态
 */
int xiaozhi_iot_is_charging(void)
{
    // TODO: 需要实现充电状态HAL接口
    return 0;
}
