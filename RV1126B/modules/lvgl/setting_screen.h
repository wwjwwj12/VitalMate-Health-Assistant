#ifndef _SETTING_SCREEN_H_
#define _SETTING_SCREEN_H_

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

lv_obj_t* setting_screen_create(void);
void setting_screen_show(void);
void setting_screen_create_entry_btn(void);

/* 控件指针 (供 lvgl_thread.cc 设置回调) */
extern lv_obj_t* g_set_drink_switch;
extern lv_obj_t* g_set_drink_interval;
extern lv_obj_t* g_set_sed_switch;
extern lv_obj_t* g_set_sed_interval;

#ifdef __cplusplus
}
#endif

#endif
