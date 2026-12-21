// xiaozhi_config.h

#ifndef XIAOZHI_CONFIG_H
#define XIAOZHI_CONFIG_H

// 小智AI服务器地址
#define XIAOZHI_OTA_URL      "https://api.tenclass.net/xiaozhi/ota/"
#define XIAOZHI_WS_URL       "wss://api.tenclass.net:443/xiaozhi/v1/"

// 设备信息配置
#define XIAOZHI_APP_NAME     "xiaozhi_linux"
#define XIAOZHI_APP_VERSION  "1.0.0"
#define XIAOZHI_BOARD_TYPE   "xiaozhi_linux_board"
#define XIAOZHI_BOARD_NAME   "xiaozhi_kelpbar_board"

// User-Agent
#define XIAOZHI_USER_AGENT   "xiaozhixuezhang"

// 配置文件路径
#define XIAOZHI_CONFIG_PATH  "/etc/xiaozhi.cfg"

/**
 * @brief 初始化配置文件
 * @return 0成功, -1失败
 */
int xiaozhi_config_init(void);

/**
 * @brief 保存配置项
 * @param key 键名
 * @param value 值
 * @return 0成功, -1失败
 */
int xiaozhi_config_save(const char *key, const char *value);

/**
 * @brief 获取或创建UUID (基于MAC地址生成固定UUID)
 * @param uuid 输出缓冲区
 * @param size 缓冲区大小
 * @param mac MAC地址 (如 "5c:8e:8b:e8:82:85")
 * @return 0成功, -1失败
 */
int xiaozhi_config_get_uuid(char *uuid, size_t size, const char *mac);

/**
 * @brief 保存Token
 * @param token Token字符串
 * @return 0成功, -1失败
 */
int xiaozhi_config_save_token(const char *token);

/**
 * @brief 获取Token
 * @param token 输出缓冲区
 * @param size 缓冲区大小
 * @return 0成功(存在), -1不存在
 */
int xiaozhi_config_get_token(char *token, size_t size);

/**
 * @brief 保存Device-Id
 * @param device_id 设备ID(MAC地址)
 * @return 0成功, -1失败
 */
int xiaozhi_config_save_device_id(const char *device_id);

/**
 * @brief 获取Device-Id
 * @param device_id 输出缓冲区
 * @param size 缓冲区大小
 * @return 0成功(存在), -1不存在
 */
int xiaozhi_config_get_device_id(char *device_id, size_t size);

#endif