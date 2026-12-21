// xiaozhi_iot.h

#ifndef XIAOZHI_IOT_H
#define XIAOZHI_IOT_H

#include "cJSON.h"

// IoT设备类型
typedef enum {
    IOT_TYPE_SPEAKER,
    IOT_TYPE_BACKLIGHT,
    IOT_TYPE_BATTERY,
    IOT_TYPE_MAX
} iot_device_type_t;

// IoT设备操作回调
typedef int (*iot_set_callback_t)(const char *name, cJSON *params);
typedef cJSON* (*iot_get_callback_t)(const char *name);

// IoT管理器
typedef struct {
    iot_set_callback_t on_set;
    iot_get_callback_t on_get;
} xiaozhi_iot_t;

/**
 * @brief 创建IoT描述符JSON
 * @return JSON对象指针，调用者需负责释放
 */
cJSON* xiaozhi_iot_create_descriptors(void);

/**
 * @brief 处理IoT控制命令
 * @param iot IoT管理器实例
 * @param json 命令JSON对象
 * @return 0成功, -1失败
 */
int xiaozhi_iot_handle_command(xiaozhi_iot_t *iot, cJSON *json);

/**
 * @brief 获取电池电量
 * @return 电量百分比 0-100
 */
int xiaozhi_iot_get_battery_level(void);

/**
 * @brief 获取充电状态
 * @return 1充电中, 0未充电
 */
int xiaozhi_iot_is_charging(void);

#endif
