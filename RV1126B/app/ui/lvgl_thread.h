#ifndef _LVGL_THREAD_H_
#define _LVGL_THREAD_H_
#include "lvgl_manager.h"
#include "main.h"

void lvgl_app(void);

/* 久坐提醒 UI (类比 ui_drinkremind, 全屏图片+按钮) */
extern lv_obj_t* ui_sedentaryremind;

#endif