/*
 * @Author: xiaozhi
 * @Date: 2024-09-24 18:56:40
 * @Last Modified by: xiaozhi
 * @Last Modified time: 2024-09-26 01:14:26
 */
#include "device_data.h"
#include <stdio.h>
#include <stdlib.h>
#include <signal.h>
#include <time.h>
#include <sys/time.h>
#include <unistd.h>
#include "file_save.h"
#include "http_manager.h"
#include "em_hal_brightness.h"
#include "em_hal_audio.h"

#include "page_conf.h"

// #define USE_SYSTEM_TIMER 1
#ifndef USE_SYSTEM_TIMER
#define USE_LVGL_TIMER 1
#endif

device_state_t device_state;

static int time_s = 0;
static int time_m = 0;
static int time_h = 0;

static time_t timep;
static struct tm time_temp;

static void warn_time_count_handle()
{
    device_state_t *device_state = get_device_state();
    // 简化：不再触发警告页面
    if (device_state->smart_coaster_connect_state == CONNECT && device_state->smart_coaster_state == ON && device_state->smart_coaster_remaining_time == 0)
    {
        device_state->smart_coaster_remaining_time = device_state->smart_coaster_time;
    }
    if (device_state->flame_sensor_connect_state == CONNECT && device_state->flame_sensor_state == ON && device_state->flame_sensor_remaining_time == 0)
    {
        device_state->flame_sensor_remaining_time = device_state->flame_sensor_time;
    }
}

static void alarm_time_count_min()
{
    // 简化：闹钟功能已移除
    if (device_state.is_open_type1)
    {
        if (device_state.alarm_time1 > 0)
        {
            device_state.alarm_time1--;
        }
        if (device_state.alarm_time1 == 0)
        {
            device_state.is_open_type1 = false;
        }
    }
    if (device_state.is_open_type2)
    {
        time(&timep);
        memcpy(&time_temp, localtime(&timep), sizeof(struct tm));
        if ((time_temp.tm_hour * 60 + time_temp.tm_min) == device_state.alarm_time2)
        {
            device_state.is_open_type2 = false;
        }
    }
}

static void timer_count()
{
    time_s++;
    warn_time_count_handle();
    // min
    if (time_s >= 60)
    {
        time_m++;
        time_s = 0;
        alarm_time_count_min();
        if (device_state.flame_sensor_state == ON)
        {
            if (device_state.flame_sensor_remaining_time > 0)
            {
                device_state.flame_sensor_remaining_time--;
            }
        }
        if (device_state.smart_coaster_state == ON)
        {
            if (device_state.smart_coaster_remaining_time > 0)
            {
                device_state.smart_coaster_remaining_time--;
            }
        }
        if (device_state.tomato_time_state == ON)
        {
            if (device_state.tomato_learn_remaining_time > 0)
            {
                device_state.tomato_learn_remaining_time--;
            }
            if (device_state.tomato_learn_remaining_time == 0)
            {
                if (device_state.tomato_rest_remaining_time > 0)
                    device_state.tomato_rest_remaining_time--;
            }
        }
    }
    // hours
    if (time_m >= 60)
    {
        time_h++;
        time_m = 0;
    }
    // day
    if (time_h >= 24)
    {
        time_h = 0;
    }
}

#ifdef USE_LVGL_TIMER
static void lv_timer_cb_func(lv_timer_t *timer)
{
    // printf("lv_timer_cb_func timer run ...\n");
    timer_count();
}
#elif USE_SYSTEM_TIMER
static void timer_handler(int signum)
{
    static int count = 0;
    printf("Timer tick %d\n", ++count);
    timer_count();
}
#endif

void device_timer_init()
{
    printf("device_timer_init\n");
#ifdef USE_LVGL_TIMER
    lv_timer_t *device_timer = lv_timer_create(lv_timer_cb_func, 1000, NULL);
#elif USE_SYSTEM_TIMER
    struct itimerval system_timer;
    // 注册信号处理函数
    signal(SIGALRM, timer_handler);
    // 初始化定时器
    system_timer.it_value.tv_sec = 1;     // 初始延迟时间，1秒
    system_timer.it_value.tv_usec = 0;    // 微秒部分
    system_timer.it_interval.tv_sec = 1;  // 重复间隔时间，1秒
    system_timer.it_interval.tv_usec = 0; // 微秒部分
    // 设置定时器
    if (setitimer(ITIMER_REAL, &system_timer, NULL) == -1)
    {
        perror("setitimer error");
    }
#endif
}

void device_param_write()
{
    int ret = file_param_write("param.cfg", &device_state, sizeof(device_state));
    if (ret == 0)
        printf("device_param_write success\n");
}

void device_param_read()
{
    int ret = file_param_read("param.cfg", &device_state, sizeof(device_state));
    if (ret == 0)
        printf("device_param_read success ble_mesh_state = %d \n", device_state.ble_mesh_state);
}

static void weather_callback_func(char *data)
{
    if (data == NULL)
        return;
    printf("---->%s\n", data);
    /* 天气字符串可能超过 50 字节，原 strcpy 会越界写坏 device_state 全局变量 */
    snprintf(device_state.weather_info, sizeof(device_state.weather_info), "%s", data);
}

static void connect_status_callback_func(WPA_WIFI_CONNECT_STATUS_E status)
{
    printf("davicedata----->connect_status_callback_func: %d\n", status);
    device_state.wifi_connect_state = status;
}

static void wifi_status_callback_func(WPA_WIFI_STATUS_E status)
{
    printf("----->wifi_status_callback_func: %d\n", status);
    device_state.wifi_state = status;
}

void update_wpa_manager_callback_fun()
{
    wpa_manager_add_callback(wifi_status_callback_func, connect_status_callback_func);
}

void init_device_state()
{

    memset(&device_state, 0, sizeof(device_state_t));

    device_state.time_type = TIME_TYPE_3;
    device_state.clock_type = 2;
    device_state.is_disp_orientation = false;

    device_param_read();

    device_state.led_r = 0;
    device_state.led_g = 0;
    device_state.led_b = 0;

    device_state.led_connect_state = DISCONNECT;
    device_state.switch_connect_state = DISCONNECT;
    device_state.mesh_switch_state = OFF;
    device_state.body_sensor_state = OFF;

    device_state.smart_coaster_connect_state = DISCONNECT;
    device_state.smart_coaster_state = OFF;
    if (device_state.smart_coaster_time == 0)
    {
        device_state.smart_coaster_time = 20;
        device_state.smart_coaster_remaining_time = 20;
    }

    device_state.body_sensor_connect_state = DISCONNECT;
    device_state.body_sensor_state = OFF;
    device_state.body_sensor_notice_type = NOTICE_TYPE_WIN_AND_AUDIO;

    device_state.flame_sensor_connect_state = DISCONNECT;
    device_state.flame_sensor_state = OFF;
    device_state.flame_sensor_data = 0;
    if (device_state.flame_sensor_time == 0)
    {
        device_state.flame_sensor_time = 20;
        device_state.flame_sensor_remaining_time = 20;
    }

    device_state.switch_battery_level = 0;
    device_state.body_sensor_battery_level = 0;
    device_state.flame_sensor_battery_level = 0;
    device_state.smart_coaster_battery_level = 0;

    device_state.wifi_connect_state = WPA_WIFI_INACTIVE;
    device_state.ble_mesh_state = DISCONNECT;

    device_state.is_open_type1 = false;
    device_state.is_open_type2 = false;

    device_state.brightness_value = em_hal_brightness_get_value();
    if (device_state.brightness_value < 15)
    {
        // 避免背光为 0 或过暗导致肉眼以为黑屏无界面
        device_state.brightness_value = 70;
        em_hal_brightness_set_value(70);
    }

    // 读取当前真实硬件音量，避免 UI 热重启覆盖正在放歌的蓝牙/AI音量
    int cur_vol = em_get_audio_vol();
    if (cur_vol <= 0 || cur_vol > 100) {
        device_state.volume_value = 75;
        em_set_audio_vol(75);
    } else {
        device_state.volume_value = cur_vol;
    }

    if (strlen(device_state.weather_city) == 0)
        strcpy(device_state.weather_city, "guangzhou");
    if (strlen(device_state.weather_info) == 0)
        strcpy(device_state.weather_info, "广州 多云 26°C");

    http_set_weather_callback(weather_callback_func);
    wpa_manager_add_callback(wifi_status_callback_func, connect_status_callback_func);
}

device_state_t *get_device_state()
{
    return &device_state;
}