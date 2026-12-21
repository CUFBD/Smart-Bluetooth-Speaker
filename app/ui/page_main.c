/*
 * @Author: xiaozhi
 * @Date: 2024-09-24 23:31:17
 * @Last Modified by: xiaozhi
 * @Description: 主界面 - 小智AI项目
 */

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <time.h>
#include <sys/time.h>
#include "lvgl.h"
#include "color_conf.h"
#include "image_conf.h"
#include "font_conf.h"
#include "page_conf.h"
#include "device_data.h"
#include "http_manager.h"
#include "lv_clock.h"
#include "em_hal_time.h"

// UI元素
static lv_obj_t *time_label = NULL;
static lv_obj_t *weather_label = NULL;
static lv_obj_t *wifi_img = NULL;
static lv_obj_t *ble_img = NULL;
static lv_obj_t *vol_img = NULL;
static lv_obj_t *alarm_img = NULL;

// 状态变量
static int sleep_time_count = 0;
static time_t timep;
static struct tm time_temp;
static lv_timer_t *refresh_timer = NULL;
static char time_str[20];
static TIME_SHOW_TYPE_E page_type = TIME_TYPE_1;
static int clock_type = 0;
static lv_clock_t lv_clock0;
static lv_clock_t lv_clock1;
static lv_clock_t lv_clock2;
static lv_style_t com_style;

// 菜单枚举
typedef enum {
    MENU_AI_XIAOZHI = 0,
    MENU_WIFI,
    MENU_SETTING,
    MENU_ABOUT,
    MENU_COUNT
} MENU_TYPE_E;

// 菜单信息
typedef struct {
    MENU_TYPE_E type;
    char name[50];
    char *img_url;
} menu_info_t;

static menu_info_t menu_info_list[] = {
    {MENU_AI_XIAOZHI, "智能音箱", GET_IMAGE_PATH("icon_menu_bt_audio.png")},
    {MENU_WIFI, "WiFi设置", GET_IMAGE_PATH("icon_menu_wifi.png")},
    {MENU_SETTING, "系统设置", GET_IMAGE_PATH("icon_menu_setting.png")},
    {MENU_ABOUT, "关于", GET_IMAGE_PATH("icon_menu_about.png")},
};

// 样式初始化
static void com_style_init(void)
{
    lv_style_init(&com_style);
    if (lv_style_is_empty(&com_style) == false)
        lv_style_reset(&com_style);
    lv_style_set_bg_color(&com_style, APP_COLOR_BLACK);
    lv_style_set_radius(&com_style, 0);
    lv_style_set_border_width(&com_style, 0);
    lv_style_set_pad_all(&com_style, 0);
}

// 字体设置
static void obj_font_set(lv_obj_t *obj, int type, uint16_t weight)
{
    lv_font_t *font = get_font(type, weight);
    if (font != NULL)
        lv_obj_set_style_text_font(obj, font, 0);
}

// 获取系统时间
static bool get_system_time(void)
{
    time(&timep);
    memcpy(&time_temp, localtime(&timep), sizeof(struct tm));

    if (time_temp.tm_hour < 10) {
        if (time_temp.tm_min < 10) {
            sprintf(time_str, "0%d:0%d", time_temp.tm_hour, time_temp.tm_min);
        } else {
            sprintf(time_str, "0%d:%d", time_temp.tm_hour, time_temp.tm_min);
        }
    } else {
        if (time_temp.tm_min < 10) {
            sprintf(time_str, "%d:0%d", time_temp.tm_hour, time_temp.tm_min);
        } else {
            sprintf(time_str, "%d:%d", time_temp.tm_hour, time_temp.tm_min);
        }
    }

    if (time_temp.tm_hour == 0 && time_temp.tm_min == 0 && time_temp.tm_sec == 1) {
        return true;
    }
    return false;
}

// 定时刷新回调
static void refresh(lv_event_t *event)
{
    device_state_t *device_state = get_device_state();

    if (page_type == TIME_TYPE_1 || page_type == TIME_TYPE_2) {
        if (get_system_time()) {
            http_get_weather_async(WEATHER_KEY, device_state->weather_city);
        }
        lv_label_set_text(time_label, time_str);
        if (page_type == TIME_TYPE_1) {
            lv_label_set_text(weather_label, device_state->weather_info);
            lv_obj_align_to(weather_label, time_label, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);
        }
    } else if (page_type == TIME_TYPE_3) {
        // 时钟模式在lv_clock中更新
    }

    // 蓝牙放歌或 AI 对话活跃期间抑制 60s 休眠跳页
    if (ui_is_media_or_ai_active()) {
        sleep_time_count = 0;
    } else {
        sleep_time_count++;
        if (sleep_time_count >= 60) {
            sleep_time_count = 0;
            init_page_sleep();
        }
    }

    // 首次WiFi连接时同步时间和天气
    static bool is_first_init = true;
    if (device_state->wifi_connect_state == WPA_WIFI_CONNECT && is_first_init) {
        http_get_weather_async(WEATHER_KEY, device_state->weather_city);
        em_hal_time_ntpd_update();
        is_first_init = false;
    }

    // 更新状态图标
    if (device_state->wifi_connect_state == WPA_WIFI_CONNECT) {
        lv_img_set_src(wifi_img, GET_IMAGE_PATH("icon_wifi_connect.png"));
    } else {
        lv_img_set_src(wifi_img, GET_IMAGE_PATH("icon_wifi_disconnect.png"));
    }

    if (device_state->ble_mesh_state == CONNECT) {
        lv_img_set_src(ble_img, GET_IMAGE_PATH("icon_ble_connect.png"));
    } else {
        lv_img_set_src(ble_img, GET_IMAGE_PATH("icon_ble_disconnect.png"));
    }

    if (device_state->volume_value == 0) {
        lv_img_set_src(vol_img, GET_IMAGE_PATH("icon_volx.png"));
    } else {
        lv_img_set_src(vol_img, GET_IMAGE_PATH("icon_vol.png"));
    }

    if (device_state->is_open_type1 == true || device_state->is_open_type2 == true) {
        lv_img_set_src(alarm_img, GET_IMAGE_PATH("icon_alarm_state.png"));
    } else {
        lv_img_set_src(alarm_img, GET_IMAGE_PATH(""));
    }
}

// 定时器管理
static void init_timer(void)
{
    if (refresh_timer == NULL)
        refresh_timer = lv_timer_create((void *)refresh, 1000, NULL);
}

static void deinit_timer(void)
{
    if (refresh_timer != NULL)
        lv_timer_del(refresh_timer);
    refresh_timer = NULL;
}

// 时间同步点击
static void time_sync_click_event_cb(lv_event_t *e)
{
    device_state_t *device_state = get_device_state();
    if (device_state->wifi_connect_state == WPA_WIFI_CONNECT) {
        em_hal_time_ntpd_update();
        http_get_weather_async(WEATHER_KEY, device_state->weather_city);
    }
}

// 屏幕点击（重置睡眠计数）
static void screen_click_event_cb(lv_event_t *e)
{
    sleep_time_count = 0;
}

// 菜单点击事件
static void menu_click_event_cb(lv_event_t *e)
{
    if (get_is_pull_down())
        return;

    char *menu_name = (char *)lv_event_get_user_data(e);
    printf("[Main] select menu = %s\n", menu_name);

    deinit_page_pulldowm_view();
    deinit_timer();
    deinit_clock0_obj(&lv_clock0);
    deinit_clock1_obj(&lv_clock2);
    deinit_clock2_obj(&lv_clock1);

    if (strcmp(menu_name, "智能音箱") == 0 || strcmp(menu_name, "小智AI") == 0) {
        delete_current_page(&com_style);
        init_page_smart_speaker();
    } else if (strcmp(menu_name, "WiFi设置") == 0) {
        delete_current_page(&com_style);
        init_page_wifi_setting();
    } else if (strcmp(menu_name, "系统设置") == 0) {
        delete_current_page(&com_style);
        init_page_system_setting();
    } else if (strcmp(menu_name, "关于") == 0) {
        delete_current_page(&com_style);
        init_page_about_us();
    }
}

// 用户头像
static lv_obj_t *init_user_avatar(lv_obj_t *parent)
{
    lv_obj_t *user_img = lv_img_create(parent);
    lv_img_set_src(user_img, GET_IMAGE_PATH("icon_user1.png"));
    lv_obj_set_align(user_img, LV_ALIGN_LEFT_MID);
    lv_obj_set_style_pad_left(user_img, 35, LV_PART_MAIN);
    return user_img;
}

// 时间显示区域
static void init_item_view(lv_obj_t *parent, TIME_SHOW_TYPE_E type)
{
    if (type == TIME_TYPE_1) {
        lv_obj_t *time_obj = lv_label_create(parent);
        time_label = time_obj;
        obj_font_set(time_obj, FONT_TYPE_LETTER, FONT_SIZE_TIME_1);
        lv_label_set_text(time_label, time_str);
        lv_obj_set_style_text_color(time_obj, APP_COLOR_WHITE, 0);
        lv_obj_align(time_obj, LV_ALIGN_TOP_MID, 0, 60);

        lv_obj_t *weather_obj = lv_label_create(parent);
        weather_label = weather_obj;
        obj_font_set(weather_obj, FONT_TYPE_LETTER, FONT_SIZE_TEXT_1);
        device_state_t *device_state = get_device_state();
        lv_label_set_text(weather_obj, device_state->weather_info);
        lv_obj_set_style_text_color(weather_obj, APP_COLOR_WHITE, 0);
        lv_obj_align_to(weather_obj, time_obj, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);
    } else if (type == TIME_TYPE_2) {
        lv_obj_t *time_obj = lv_label_create(parent);
        time_label = time_obj;
        obj_font_set(time_obj, FONT_TYPE_NUMBER, FONT_SIZE_MAX);
        lv_label_set_text(time_label, time_str);
        lv_obj_set_style_text_color(time_obj, APP_COLOR_WHITE, 0);
        lv_obj_align(time_obj, LV_ALIGN_CENTER, 0, -10);
    } else if (type == TIME_TYPE_3) {
        lv_obj_t *clock = NULL;
        if (clock_type == 0) {
            clock = init_clock0_obj(parent, &lv_clock0);
        } else if (clock_type == 1) {
            clock = init_clock1_obj(parent, &lv_clock1);
        } else {
            clock = init_clock2_obj(parent, &lv_clock2);
        }
        lv_obj_align(clock, LV_ALIGN_CENTER, 0, 0);
    }
}

// 信息视图
static lv_obj_t *init_info_view(lv_obj_t *parent)
{
    lv_obj_t *cont = lv_obj_create(parent);
    lv_obj_set_size(cont, 240, LV_PCT(100));
    lv_obj_center(cont);
    lv_obj_add_style(cont, &com_style, 0);
    lv_obj_add_flag(cont, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cont, time_sync_click_event_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(cont, screen_click_event_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);

    init_item_view(cont, page_type);
    return cont;
}

// 菜单项
static lv_obj_t *init_item(lv_obj_t *parent, char *imgurl, char *str)
{
    lv_obj_t *cont = lv_obj_create(parent);
    lv_obj_set_size(cont, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_center(cont);
    lv_obj_add_style(cont, &com_style, 0);
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(cont, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_pad_top(cont, 60, LV_PART_MAIN);
    lv_obj_add_event_cb(cont, screen_click_event_cb, LV_EVENT_PRESSED, NULL);

    lv_obj_t *img = lv_img_create(cont);
    lv_img_set_src(img, imgurl);

    lv_obj_t *label = lv_label_create(cont);
    obj_font_set(label, FONT_TYPE_LETTER, FONT_SIZE_TEXT_2);
    lv_label_set_text(label, str);
    lv_obj_set_style_text_color(label, APP_COLOR_WHITE, 0);
    lv_obj_align_to(label, img, LV_ALIGN_OUT_BOTTOM_MID, 0, 10);

    lv_obj_add_event_cb(cont, menu_click_event_cb, LV_EVENT_CLICKED, lv_label_get_text(label));
    return cont;
}

// 菜单列表
static lv_obj_t *init_menu_list(lv_obj_t *parent)
{
    lv_obj_t *cont = lv_obj_create(parent);
    lv_obj_set_size(cont, 900, LV_PCT(100));
    lv_obj_center(cont);
    lv_obj_add_style(cont, &com_style, 0);
    lv_obj_set_flex_flow(cont, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_gap(cont, 30, 0);
    lv_obj_set_style_bg_opa(cont, LV_OPA_0, 0);
    lv_obj_set_style_bg_opa(cont, LV_OPA_0, LV_PART_SCROLLBAR | LV_STATE_DEFAULT);
    lv_obj_set_style_bg_opa(cont, LV_OPA_0, LV_PART_SCROLLBAR | LV_STATE_SCROLLED);
    lv_obj_set_style_pad_left(cont, 40, 0);
    lv_obj_set_style_pad_right(cont, 40, 0);
    lv_obj_add_event_cb(cont, screen_click_event_cb, LV_EVENT_PRESSED, NULL);

    int length = sizeof(menu_info_list) / sizeof(menu_info_t);
    if (access("/usr/res/image/icon_menu_bt_audio.png", F_OK) != 0) {
        menu_info_list[0].img_url = GET_IMAGE_PATH("icon_menu_ai_xiaozhi.png");
    }
    for (int index = 0; index < length; index++) {
        init_item(cont, menu_info_list[index].img_url, menu_info_list[index].name);
    }

    return cont;
}

// 下拉视图
static lv_obj_t *scroll_view = NULL;

static lv_obj_t *init_scroll_view(void)
{
    scroll_view = lv_obj_create(lv_scr_act());
    lv_obj_set_size(scroll_view, LV_PCT(100), LV_PCT(100));
    lv_obj_clear_flag(scroll_view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_bg_color(scroll_view, APP_COLOR_BLACK, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_add_style(scroll_view, &com_style, LV_PART_MAIN | LV_STATE_DEFAULT);
    lv_obj_set_style_opa(scroll_view, LV_OPA_90, 0);
    lv_obj_set_pos(scroll_view, 0, -280);
    init_page_pulldowm_view(scroll_view);
    return scroll_view;
}

// 状态图标
static void init_status_icon(lv_obj_t *parent)
{
    wifi_img = lv_img_create(parent);
    if (get_device_state()->wifi_connect_state == WPA_WIFI_CONNECT) {
        lv_img_set_src(wifi_img, GET_IMAGE_PATH("icon_wifi_connect.png"));
    } else {
        lv_img_set_src(wifi_img, GET_IMAGE_PATH("icon_wifi_disconnect.png"));
    }
    lv_obj_set_align(wifi_img, LV_ALIGN_TOP_RIGHT);
    lv_obj_set_style_pad_right(wifi_img, 40, LV_PART_MAIN);
    lv_obj_set_style_pad_top(wifi_img, 10, LV_PART_MAIN);

    ble_img = lv_img_create(parent);
    lv_img_set_src(ble_img, GET_IMAGE_PATH("icon_ble_disconnect.png"));
    lv_obj_align_to(ble_img, wifi_img, LV_ALIGN_OUT_LEFT_BOTTOM, -10, 0);

    vol_img = lv_img_create(parent);
    if (get_device_state()->volume_value == 0) {
        lv_img_set_src(vol_img, GET_IMAGE_PATH("icon_volx.png"));
    } else {
        lv_img_set_src(vol_img, GET_IMAGE_PATH("icon_vol.png"));
    }
    lv_obj_align_to(vol_img, ble_img, LV_ALIGN_OUT_LEFT_BOTTOM, -10, 0);

    alarm_img = lv_img_create(parent);
    if (get_device_state()->is_open_type1 == true || get_device_state()->is_open_type2 == true) {
        lv_img_set_src(alarm_img, GET_IMAGE_PATH("icon_alarm_state.png"));
    } else {
        lv_img_set_src(alarm_img, GET_IMAGE_PATH(""));
    }
    lv_obj_align_to(alarm_img, vol_img, LV_ALIGN_OUT_LEFT_BOTTOM, -10, 0);
}

// 主界面初始化
void init_page_main(void)
{
    update_wpa_manager_callback_fun();
    page_type = get_device_state()->time_type;
    clock_type = get_device_state()->clock_type;
    get_system_time();

    com_style_init();
    lv_obj_t *cont = lv_obj_create(lv_scr_act());
    lv_obj_set_size(cont, LV_PCT(100), LV_PCT(100));
    lv_obj_center(cont);
    lv_obj_add_style(cont, &com_style, 0);
    lv_obj_clear_flag(cont, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(cont, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(cont, screen_click_event_cb, LV_EVENT_CLICKED, NULL);

    // 用户头像
    lv_obj_t *user_avatar_obj = NULL;
    if (page_type == TIME_TYPE_2) {
        lv_obj_t *gif_obj = lv_gif_create(cont);
        lv_gif_set_src(gif_obj, GET_IMAGE_PATH("earth02.gif"));
        lv_obj_set_align(gif_obj, LV_ALIGN_LEFT_MID);
        lv_obj_align(gif_obj, LV_ALIGN_LEFT_MID, -30, 20);
        user_avatar_obj = gif_obj;
    } else {
        user_avatar_obj = init_user_avatar(cont);
    }

    // 下拉视图
    init_scroll_view();

    // 背景图片
    lv_obj_t *bg_img = lv_img_create(cont);
    lv_img_set_src(bg_img, GET_IMAGE_PATH("main_bg.png"));
    lv_obj_align(bg_img, LV_ALIGN_RIGHT_MID, -2, 0);

    // 信息视图
    lv_obj_t *info_obj = init_info_view(cont);
    lv_obj_align_to(info_obj, user_avatar_obj, LV_ALIGN_OUT_RIGHT_MID, 40, 0);

    // 菜单列表
    lv_obj_t *menu_obj = init_menu_list(cont);
    lv_obj_align_to(menu_obj, info_obj, LV_ALIGN_OUT_RIGHT_MID, 20, 0);

    // 菜单背景
    lv_obj_t *left_bg_img = lv_img_create(cont);
    lv_img_set_src(left_bg_img, GET_IMAGE_PATH("main_menu_bg_left.png"));
    lv_obj_align_to(left_bg_img, info_obj, LV_ALIGN_OUT_RIGHT_MID, 20, 0);

    lv_obj_t *right_bg_img = lv_img_create(cont);
    lv_img_set_src(right_bg_img, GET_IMAGE_PATH("main_menu_bg_right.png"));
    lv_obj_set_align(right_bg_img, LV_ALIGN_RIGHT_MID);
    lv_obj_set_style_pad_right(right_bg_img, 0, LV_PART_MAIN);

    // 状态图标
    init_status_icon(cont);

    // 启动定时器
    init_timer();
}
