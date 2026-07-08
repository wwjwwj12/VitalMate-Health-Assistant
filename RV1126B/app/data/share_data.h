#ifndef _SHARE_DATA_H_
#define _SHARE_DATA_H_

#include <opencv2/opencv.hpp>
#include <mutex>
#include <vector>
#include <cstdint>
#include "ai_manager.h"
#include "Debug.h"

// ========== 数据结构 ==========

/* 姿态校准数据 (持久化) */
#define PCALIB_MAGIC     0x504F5354   // "POST"
#define PCALIB_VERSION   1
#define PCALIB_FILE_PATH "/userdata/posture_calib.bin"

struct PostureCalibData {
    uint32_t magic   = PCALIB_MAGIC;
    uint32_t version = PCALIB_VERSION;
    int64_t  timestamp = 0;
    bool     valid   = false;

    // 人体框位置 (640x640, 用于过滤人群)
    int ref_bbox_cx = 0, ref_bbox_cy = 0;
    int ref_bbox_w  = 0, ref_bbox_h  = 0;

    // 姿态基线 (与 stereo_pose_process 一致)
    float head_forward_ratio = 0;
    float roundness_ratio    = 0;
    float face_angle         = 0;
    float shoulder_angle     = 0;
    float shoulder_width     = 0;

    uint32_t checksum = 0;
};

struct DailyDrinkRecord {
    int64_t date;  // YYYYMMDD
    int count;
};

struct DrinkingData {
    int today_count        = 0;
    int today_skip_count   = 0;
    int interval_option    = 1;
    int interval_minutes[9] = {20, 30, 40, 50, 60, 90, 120, 150, 180};
    int64_t last_drink_time = 0;
    bool remind_enabled    = true;
};

struct SedentaryData {
    bool remind_enabled    = true;
    int  interval_option   = 0;
    int  interval_minutes[6] = {40, 50, 60, 90, 120, 180};
    int  current_sit_min   = 0;     // 本次久坐分钟数
    int  today_sit_min     = 0;     // 今日累计分钟数
    
};

// ========== 共享数据类 ==========

class SharedData {
public:
    static SharedData& getInstance() {
        static SharedData instance;
        return instance;
    }

    // ---- UI ----
    uint8_t which_camera_to_show(void)     { return which_camera_show; }
    void    set_camera_to_show(uint8_t v)   { which_camera_show = v; SD_DEBUG_UI("set_camera_to_show: " << (int)v); }

    // ---- 姿态数据 ----
    bool getPoseData(YOLOv8_pose_result& out) const;
    bool getPoseFrame(cv::Mat& frame) const;
    void setPoseData(const cv::Mat& frame, const YOLOv8_pose_result& data);
    void setStereoFrames(const cv::Mat& left_rect, const cv::Mat& right_rect);
    bool getStereoFrames(cv::Mat& left_rect, cv::Mat& right_rect) const;
    bool getLeftRectified(cv::Mat& frame) const;
    bool getRightRectified(cv::Mat& frame) const;

    // ---- 目标检测数据 ----
    bool getOdData(YOLOv8_od_result& out) const;
    bool getOdFrame(cv::Mat& frame) const;
    void setOdData(const cv::Mat& frame, const YOLOv8_od_result& data);

    // ---- 喝水数据（纯存储，逻辑由 DrinkManager 管理）----
    void Drink_add_onece(void);
    void Drink_set_interval(const int& interval);
    void Drink_update_day(void);
    DrinkingData Drink_getData() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return drinking_data_;
    }

    // ---- 久坐数据 ----
    SedentaryData getSedentaryData() const {
        std::lock_guard<std::mutex> lock(mtx_);
        return sedentary_data_;
    }
    void setSedentaryEnabled(bool en);       // UI开关
    void setSedentaryInterval(int option);   // UI间隔
    void setSedentarySitTime(int current_min, int today_min);  // Manager更新计时

    // ---- 姿态校准 ----
    const PostureCalibData& getPostureCalib() const;
    void setPostureCalib(const PostureCalibData& data);
    bool postureCalibLoad();
    bool postureCalibSave();

    // ---- 校准预览帧 (15Hz 独立采集) ----
    void setCalibFrame(const cv::Mat& frame);
    bool getCalibFrame(cv::Mat& frame) const;
    void setCalibPreviewActive(bool active);
    bool isCalibPreviewActive() const;

    // ---- 系统时间 ----
    void time_getcurrent(tm& time) const;
    void time_getcurrent_stamp(time_t& time) const;
    void time_setcurrent(const time_t& timer);

private:
    SharedData();

    mutable std::mutex mtx_;

    // AI 原始数据
    YOLOv8_pose_result pose_data_;
    cv::Mat             pose_frame_;
    cv::Mat             left_rect_;
    cv::Mat             right_rect_;
    YOLOv8_od_result    od_data_;
    cv::Mat             od_frame_;

    // 喝水相关
    std::vector<DailyDrinkRecord> history;
    DrinkingData drinking_data_;

    // 久坐相关
    SedentaryData sedentary_data_;

    // 姿态校准
    PostureCalibData posture_calib_;

    // 校准预览
    cv::Mat calib_frame_;
    bool    calib_preview_active_ = false;

    // 系统
    uint8_t which_camera_show =3;
    tm     timer;
    time_t time_stamp;
};

#endif
