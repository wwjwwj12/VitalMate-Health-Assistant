/*AI生产者线程：调用task_scheduler，将原始推理数据填入shared_data*/
#include <opencv2/opencv.hpp>
#include <iostream>
#include <thread>
#include <chrono>
#include "ai_manager.h"
#include "ai_thread.h"
#include "lvgl_thread.h"
#include "share_data.h"
#include "main.h"
#include "drink_detect.h"
#include "common.h"
#include "stereo_calib.h"
#include "stereo_pose_process.h"

auto &model = AIModelManager::getInstance();
const char *model_od_path = "./model/yolov8n1.rknn";
const char *model_pose_path = "./model/yolov8n-pose.rknn";
const char *whisper_encoder_path = "./model/whisper_encoder.rknn";
const char *whisper_decoder_path = "./model/whisper_decoder.rknn";
const char *whisper_vocab_path = "./model/vocab_zh.txt";
const char *whisper_mel_filters_path = "./model/mel_80_filters.txt";
// ==================== 双目摄像头 ====================
// 双目摄像头输入为 3840×1080（左右并排），也可以是 1920×1080×2 合并
cv::VideoCapture cap(52, cv::CAP_V4L2);
std::mutex app_mtx;
std::condition_variable app_cv;

StereoCalib stereo_calib;
bool stereo_available = false;

// ==================== od_model_task ====================

void od_model_task()
{
    auto t0 = std::chrono::steady_clock::now();

    cv::Mat frame;
    cap >> frame;
    auto t1 = std::chrono::steady_clock::now();

    if (frame.empty())
    {
        std::cout << "Failed to capture frame!" << std::endl;
        return;
    }

    cv::flip(frame, frame, -1); // 180度旋转

    // 双目模式下，只取左半部分（左相机）给 OD 模型
    int mid = frame.cols / 2;
    cv::Mat left_raw = frame(cv::Rect(0, 0, mid, frame.rows));

    cv::Mat resized_frame;
    cv::resize(left_raw, resized_frame, cv::Size(640, 640));
    YOLOv8_od_result results;
    model.Od_Mode_Run(resized_frame, results);
    auto t2 = std::chrono::steady_clock::now();

    cv::Mat show_frame;
    cv::resize(left_raw, show_frame, cv::Size(1024, 600));

    shared_data.setOdData(show_frame, results);
    
    ai_event_queue.push(EventType::AI_OD_UPDATED);

    auto t3 = std::chrono::steady_clock::now();
    int cap_ms  = std::chrono::duration_cast<std::chrono::milliseconds>(t1 - t0).count();
    int infer_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t2 - t1).count();
    int total_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t3 - t0).count();
    // std::cout << "[od] cap=" << cap_ms << "ms infer=" << infer_ms << "ms total=" << total_ms << "ms" << std::endl;
}

// ==================== pose_model_task ====================

void pose_model_task()
{
    // ---- ① 双目图像左右分帧 ----
    cv::Mat frame;
    cap >> frame;

    if (frame.empty())
    {
        std::cout << "Failed to capture frame!" << std::endl;
        return;
    }

    cv::flip(frame, frame, -1); // 180度旋转

    int mid = frame.cols / 2;
    // 注意：该摄像头输出为 右-左 拼接（前1920=右眼，后1920=左眼）
    cv::Mat left_raw = frame(cv::Rect(0, 0, mid, frame.rows));
    cv::Mat right_raw  = frame(cv::Rect(mid, 0, mid, frame.rows));

    // ---- ② 校正 ----
    cv::Mat left_rect, right_rect;
    if (stereo_available)
    {
        cv::remap(left_raw,  left_rect,  stereo_calib.map1_l, stereo_calib.map2_l, cv::INTER_LINEAR);
        cv::remap(right_raw, right_rect, stereo_calib.map1_r, stereo_calib.map2_r, cv::INTER_LINEAR);
    }
    else
    {
        left_rect  = left_raw;
        right_rect = right_raw;
    }

    // ---- ③ 左图下采样 → YOLO-pose（640×640）----
    cv::Mat left_ds;
    cv::resize(left_rect, left_ds, cv::Size(640, 640));

    YOLOv8_pose_result results;
    model.Pose_Mode_Run(left_ds, results);

    // ---- ④ 生成 show_frame（左校正图 → 1024×600 给 UI）----
    cv::Mat show_frame;
    cv::resize(left_rect, show_frame, cv::Size(1024, 600));

    // ---- ⑤ 存入 SharedData（包含 bbox、左右校正图）----
    shared_data.setPoseData(show_frame, results);
    shared_data.setStereoFrames(left_rect, right_rect);

    // ---- ⑥ 触发事件 ----
    ai_event_queue.push(EventType::AI_POSE_UPDATED);
}

// ==================== ai_event_process ====================

void ai_event_process(void)
{
    Event_bus.subscribe(EventType::AI_OD_UPDATED, Drinking_detect);

    while (1)
    {
        EventType msg = ai_event_queue.pop();

        switch (msg)
        {
        case EventType::AI_POSE_UPDATED:
            Event_bus.publish(EventType::AI_POSE_UPDATED);
            break;
        case EventType::AI_OD_UPDATED:
            Event_bus.publish(EventType::AI_OD_UPDATED);
            break;
        }
    }

    cap.release();
}

// ==================== ai_app ====================

void ai_app(void)
{
    int ret;

    if (!cap.isOpened())
    {
        std::cout << "Failed to open camera!" << std::endl;
        return;
    }
    cap.set(cv::CAP_PROP_FOURCC, cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
    cap.set(cv::CAP_PROP_FPS, 30);
    cap.set(cv::CAP_PROP_BUFFERSIZE, 1);
    cap.set(cv::CAP_PROP_FRAME_WIDTH, 3840);
    cap.set(cv::CAP_PROP_FRAME_HEIGHT, 1080);
    cap.set(cv::CAP_PROP_EXPOSURE, 0.3);
    cap.set(cv::CAP_PROP_BRIGHTNESS, 0.5);
    cap.set(cv::CAP_PROP_CONTRAST, 0.7);

    // ---- YOLO 初始化 ----
    std::cout << "[ai] model init start..." << std::endl;
    auto t_init0 = std::chrono::steady_clock::now();
    ret = model.init(model_pose_path, model_od_path);
    auto t_init1 = std::chrono::steady_clock::now();
    int init_ms = std::chrono::duration_cast<std::chrono::milliseconds>(t_init1 - t_init0).count();
    std::cout << "[ai] model init done: " << init_ms << "ms ret=" << ret << std::endl;
    if (ret != 0)
    {
        printf("init_yolov8_model fail! \n");
        return;
    }

    // ---- Whisper 初始化 ----
    bool whisper_ok = model.initWhisper(whisper_encoder_path, whisper_decoder_path,
                                         whisper_vocab_path, whisper_mel_filters_path);
    printf("[ai] whisper init: %s\n", whisper_ok ? "ok" : "FAIL");

    // ---- 加载立体标定 ----
    if (stereo_calib.load("calib_bin")) {
        stereo_available = true;
        std::cout << "[ai] 立体标定已加载" << std::endl;
    } else {
        stereo_available = false;
        std::cout << "[ai] 立体标定加载失败, stereo off" << std::endl;
    }

    // ---- 加载姿态校准基线 ----
    shared_data.postureCalibLoad();
    {
        const PostureCalibData& c = shared_data.getPostureCalib();
        if (c.valid) {
            printf("[ai] 姿态校准基线已加载: head_r=%.3f round_r=%.3f\n",
                   c.head_forward_ratio, c.roundness_ratio);
        } else {
            printf("[ai] 无姿态校准基线, 请进行校准\n");
        }
    }
    // stereo_pose_process_init();

    // ---- 校准预览采集 (15Hz, 仅在校准界面打开时工作) ----
    AI_Scheduler.add_task("calib_capture", std::chrono::milliseconds(66), []{
        if (!shared_data.isCalibPreviewActive()) return;
        cv::Mat frame;
        cap >> frame;
        if (frame.empty()) return;
        cv::flip(frame, frame, -1);
        int mid = frame.cols / 2;
        cv::Mat left = frame(cv::Rect(0, 0, mid, frame.rows));
        cv::Mat show;
        cv::resize(left, show, cv::Size(1024, 600));
        shared_data.setCalibFrame(show);
    });

    // ---- 双模型分时调度（各自拍照）----
    AI_Scheduler.add_task("pose_model", std::chrono::milliseconds(def_pose_mode_interval), pose_model_task);
    AI_Scheduler.add_task("od_model", std::chrono::milliseconds(def_od_mode_interval), od_model_task);

    std::cout << "[ai] scheduler start, od=" << def_od_mode_interval
              << "ms pose=" << def_pose_mode_interval << "ms" << std::endl;
    std::thread ai_event_thread(ai_event_process);
    ai_event_thread.detach();
    AI_Scheduler.work_loop();
}
