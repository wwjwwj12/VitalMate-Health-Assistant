

#include "lvgl_manager.h"
#include "wifi_manager.h"
#include "health_screen.h"
#include "calibration_screen.h"
#include "ai_health_screen.h"
#include "health_profile_screen.h"
#include <string.h>
#include <time.h>
#include <iostream>
#include <unistd.h>
#include <thread>
#include <chrono>
#include <deque>

// 摄像头视频显示类
ui_camera ui_camera_show(1024 * 600 * 3); // 姿态

// 直接转发给底层 ui 模块
void lvgl_module_register_pose_callback(ai_pose_callback_t callback)
{
    ai_pose_register_callback(callback);
}

__attribute__((weak)) void ui_timer_callback(void) {}
std::string Healthremind1 = "喝水提醒：距离上次喝水已经过了40分钟";
std::string Healthremind2 = "久坐提醒：已经久坐1小时";
extern "C" void health_remind_tick(void);

void my_callback(lv_timer_t *timer)
{
    ui_timer_callback();
    health_remind_tick();
}
/// @brief
/// @param name
/// @param dflt
/// @return /
static const char *getenv_default(const char *name, const char *dflt)
{
    return getenv(name) ?: dflt;
}
static void lv_linux_disp_init(void)
{
    const char *device = getenv_default("LV_LINUX_DRM_CARD", "/dev/dri/card0");
    lv_display_t *disp = lv_linux_drm_create();
    lv_linux_drm_set_file(disp, device, -1);
}

void lvgl_demo_init(void)
{
    lv_init();

    /*Linux display device init*/
    lv_display_t *disp = lv_linux_drm_create();
    lv_linux_drm_set_file(disp, "/dev/dri/card0", -1);
    lv_indev_t *touch;
    touch = lv_evdev_create(LV_INDEV_TYPE_POINTER, "/dev/input/event2");

    /*Create a Demo*/

    ui_init();

    /* Screen1 入口图标 (由各模块自行注册) */
    health_screen_create_entry_btn();
    calibration_screen_create_entry_btn();
    ai_health_screen_create_entry_btn();
    health_profile_screen_create_entry_btn();

    lv_timer_create(my_callback, 1000, NULL);
    std::thread wifi_isconnect_thread(Detect_connect_state);
    wifi_isconnect_thread.detach();
}
