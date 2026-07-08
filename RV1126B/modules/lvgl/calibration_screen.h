#ifndef _CALIBRATION_SCREEN_H_
#define _CALIBRATION_SCREEN_H_

#include "lvgl/lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/* 回调 (由 lvgl_thread.cc 设置) */
typedef bool (*calib_frame_cb)(void** data, int* w, int* h);
typedef void (*calib_active_cb)(bool active);
typedef void (*calib_ctrl_cb)(bool start);         /* 控制模型速率 */
typedef bool (*calib_pose_cb)(void* kp, int* bbox);/* 获取pose+bbox */
typedef void (*calib_save_cb)(const void* data);   /* 保存校准 */
extern calib_frame_cb  g_calib_frame_cb;
extern calib_active_cb g_calib_active_cb;
extern calib_ctrl_cb   g_calib_ctrl_cb;
extern calib_pose_cb   g_calib_pose_cb;
extern calib_save_cb   g_calib_save_cb;

lv_obj_t* calibration_screen_create(void);
void calibration_screen_show(void);
void calibration_screen_on_leave(void);
void calibration_screen_create_entry_btn(void);
lv_obj_t* calibration_screen_get_preview_image(void);

#ifdef __cplusplus
}
#endif

#endif
