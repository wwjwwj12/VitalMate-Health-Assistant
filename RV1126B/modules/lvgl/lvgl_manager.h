#ifndef _LVGL_MANAGER_H_
#define _LVGL_MANAGER_H_
#include "lvgl/lvgl.h"
#include "ui.h"
#include "ui_passing.h"
#include <opencv2/opencv.hpp>
#include <memory>
#ifdef __cplusplus
extern "C" {
#endif

class ui_camera
{
private:
 std::vector<uint8_t> img_buf;
 lv_image_dsc_t img_dsc;
 bool camera_show_enable=false;
 std::mutex mutex_;
public:
ui_camera(size_t buf_size) : img_buf(buf_size)
{
    // img_buf.reset((uint8_t*)malloc(buf_size));
}
bool ui_camera_show_is_enable(void){
    // std::lock_guard<std::mutex> look(mutex_);
    return camera_show_enable;
}
void ui_camera_show_enable(void){
    // std::lock_guard<std::mutex> look(mutex_);
     camera_show_enable=true;
}
void ui_camera_show_disable(void){
    //  std::lock_guard<std::mutex> look(mutex_);
     camera_show_enable=false;
}

void ui_camera_show(cv::Mat& frame){
// std::lock_guard<std::mutex> look(mutex_);
        int w = frame.cols, h = frame.rows;
        size_t needed = w * h * 3;
        
        // vector 会自动扩容
        if (needed > img_buf.size()) {
            img_buf.resize(needed);
        }
        
        img_dsc.header.cf = LV_COLOR_FORMAT_RGB888;
        img_dsc.data = img_buf.data();
        memcpy(img_buf.data(), frame.data, needed);
        img_dsc.header.w = w;
        img_dsc.header.h = h;
        img_dsc.data_size = needed;
    lv_image_set_src(ui_uiImgCamera, &img_dsc);
}
};
// 上上层需要实现这个函数
typedef void (*ai_pose_callback_t)(void);

// lvgl_module 提供的注册接口（转发给 ui 模块）
void lvgl_module_register_pose_callback(ai_pose_callback_t callback);
extern ui_camera ui_camera_show;


void lvgl_demo_init(void);

void ui_timer_callback(void)__attribute__((weak));
#ifdef __cplusplus
}
#endif

#endif

