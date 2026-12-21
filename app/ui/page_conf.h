#ifndef _PAGE_CONF_H_
#define _PAGE_CONF_H_

#include <stdbool.h>
#include "audio_player_async.h"
#include "em_hal_audio.h"
#include "lvgl.h"
#include "music_conf.h"

typedef enum {
    TYPE_BODY_SENSOR = 0,
    TYPE_SMART_COASTER,
    TYPE_FLAME_SENSOR,
} SETTING_PARAM_TYPE_E;

typedef enum {
    WARN_BODY_SENSOR_TRIGGER = 0,
    WARN_SMART_COASTER_TRIGGER,
    WARN_FLAME_SENSOR_TRIGGER,
} WARNING_TYPE_E;

typedef enum {
    ALARM_ALARM_CLOCK_TRIGGER = 0,
} ALARM_TYPE_E;

void delete_current_page(lv_style_t *style);

void ui_ipc_bus_init(void);
bool ui_is_media_or_ai_active(void);

void init_page_main(void);
void init_page_wifi_setting(void);
void init_page_system_setting(void);
void init_page_about_us(void);
void init_page_pulldowm_view(lv_obj_t *view);
void deinit_page_pulldowm_view(void);
void init_page_sleep(void);
bool get_is_pull_down(void);
void init_page_connect_loading(const char *name, const char *psw);
void init_page_smart_speaker(void);
void init_page_ai(void);

#endif
