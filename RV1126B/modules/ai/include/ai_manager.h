#ifndef _AI_MANAGER_H_
#define _AI_MANAGER_H_
#include <opencv2/opencv.hpp>
#include "common.h"
#include "yolov8.h"
#include "yolov8-pose.h"
#include "whisper_model.h"
#include <unistd.h>
#include <vector>
#include <chrono>
image_buffer_t cvmat_to_image_buffer(cv::Mat &rgb_mat, const cv::Mat &bgr_mat);

typedef struct
{
    std::vector<yolov8_pose_result> result;
    int64_t timestamp_ms;
    image_rect_t person_bbox;   // 最大面积人物的bbox（原始坐标，640×640）
} YOLOv8_pose_result;
class YOLOv8_pose_Model 
{
public:
    bool init(const char *model_path) 
    {
        // 调用官方的初始化函数
        int ret = init_yolov8_pose_model(model_path, &ctx);
        return ret;
    }

    int detect(const cv::Mat &frame)
    {
        // 1. cv::Mat -> image_buffer_t
        cv::Mat rgb_frame; // 持久变量
        image_buffer_t img = cvmat_to_image_buffer(rgb_frame, frame);
        // 2. 推理
        yolov8_pose_result_list results_;
        memset(&results_, 0, sizeof(yolov8_pose_result_list));
        results.result.clear();
        int ret = inference_yolov8_pose_model(&ctx, &img, &results_);
        for (int i = 0; i < results_.count; i++)
        {
            results.result.push_back(results_.results[i]);
        }
        auto now = std::chrono::system_clock::now();
        // 2. 转换成毫秒数
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch());
        results.timestamp_ms = ms.count();
    
        return ret;
    }
    const YOLOv8_pose_result &getResults() const
    {
        return results;
    }
   
    YOLOv8_pose_Model()
    {
        memset(&ctx, 0, sizeof(yolov8_pose_context_t));
    }
    ~YOLOv8_pose_Model()
    {
        release_yolov8_pose_model(&ctx);
    }

private:
    yolov8_pose_context_t ctx;
    YOLOv8_pose_result results;
    
};

typedef struct
{
    std::vector<yolov8_result> result;
    int64_t timestamp_ms;
} YOLOv8_od_result;

class YOLOv8_od_Model
{
public:
    bool init(const char *model_path) 
    {
        // 调用官方的初始化函数
        int ret = init_yolov8_model(model_path, &ctx);
        return ret;
    }

    YOLOv8_od_result  detect(const cv::Mat &frame) 
    {
    static std::mutex mtx; // 简单测试用，正式代码需整合到类里
    std::lock_guard<std::mutex> lock(mtx);
        yolov8_result_list all_results;
        memset(&all_results, 0, sizeof(yolov8_result_list));
        // 1. cv::Mat -> image_buffer_t
        cv::Mat rgb_frame; // 持久变量
        image_buffer_t img = cvmat_to_image_buffer(rgb_frame, frame);
    
        // 2. 推理
        int ret = inference_yolov8_model(&ctx, &img, &all_results);

        YOLOv8_od_result new_results;
                
         
        for (int i = 0; i < all_results.count; i++)
        {
            yolov8_result &all_results_ = all_results.results[i];
            if (all_results_.prop > 0.5)
            {
                // if ((all_results_.cls_id == 41))//杯子
                // {
                //    all_results_.cls_id=1;
                    new_results.result.push_back(all_results_);
                // }
            }
            
        }
        auto now = std::chrono::system_clock::now();
        // 2. 转换成毫秒数
        auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch());
        new_results.timestamp_ms = ms.count();
        

        return new_results;
    }
    // const YOLOv8_od_result getResults() const
    // {

    // }

    YOLOv8_od_Model()
    {

        object_id = {44, 45, 47};
        memset(&ctx, 0, sizeof(yolov8_context_t));
    }
    ~YOLOv8_od_Model()
    {
        release_yolov8_model(&ctx);
    }

private:
    yolov8_context_t ctx;
    YOLOv8_od_result results; 
    std::vector<int> object_id;
};


class AIModelManager
{
public:
    static AIModelManager &getInstance()
    {
        static AIModelManager instance;
        return instance;
    }

    // 初始化两个模型
    bool init(const char *pose_model_path, const char *od_model_path)
    {
        m_pose_model = std::make_unique<YOLOv8_pose_Model>();
        m_od_model = std::make_unique<YOLOv8_od_Model>();

        bool ret1 = m_pose_model->init(pose_model_path);
        bool ret2 = m_od_model->init(od_model_path);

        return (ret1 && ret2);
    }


    bool Pose_Mode_Run(const cv::Mat &frame, YOLOv8_pose_result &pose_result)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
    if (m_pose_model->detect(frame)== 0)
        {
            pose_result = m_pose_model->getResults();
            return 1;
        }
        return -1;
    }
    bool Od_Mode_Run(const cv::Mat &frame, YOLOv8_od_result &od_result)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
    // if (m_od_model->detect(frame)== 0)
    //     {
        // auto t1 = std::chrono::steady_clock::now();
        od_result = m_od_model->detect(frame);
        // auto t2 = std::chrono::steady_clock::now();
        // auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(t2 - t1).count();
        // printf("od_model推理完成，耗时 %ld ms ===\n", elapsed);
            // std::cout<<"count: "<<od_result.result.size()<<std::endl;
            // std::cout<<"timestamp_ms: "<<od_result.timestamp_ms<<std::endl;
             return 1;
        // }
        // return -1;
    }

    bool initWhisper(const char *encoder_path, const char *decoder_path,
                     const char *vocab_path, const char *mel_filters_path)
    {
        m_whisper = std::make_unique<Whisper_Model>();
        return m_whisper->init(encoder_path, decoder_path, vocab_path, mel_filters_path);
    }

    std::string Whisper_Run(const std::vector<float>& audio_samples, bool is_chinese = true)
    {
        if (!m_whisper) return "";
        return m_whisper->recognize(audio_samples, is_chinese);
    }

private:
    AIModelManager() = default;

    std::unique_ptr<YOLOv8_pose_Model> m_pose_model;
    std::unique_ptr<YOLOv8_od_Model> m_od_model;
    std::unique_ptr<Whisper_Model> m_whisper;
    std::mutex m_mutex;
};
#endif