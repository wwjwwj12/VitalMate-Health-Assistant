#ifndef _RKNN_YOLOV8_POSE_DEMO_POSTPROCESS_H_
#define _RKNN_YOLOV8_POSE_DEMO_POSTPROCESS_H_

#include <stdint.h>
#include <vector>
#include "rknn_api.h"
#include "common.h"
#include "image_utils.h"
#include "yolov8-pose.h"

#define OBJ_NAME_MAX_SIZE1 64
#define OBJ_NUMB_MAX_SIZE1 128
#define OBJ_CLASS_NUM1 1
#define NMS_THRESH1 0.4
#define BOX_THRESH1 0.5
#define PROP_BOX_SIZE1 (5 + OBJ_CLASS_NUM)

// class yolov8_pose_context_t;
// 索引对应关系
// keypoints[0]  = 鼻子    (x, y, conf)
// keypoints[1]  = 左眼    (x, y, conf)
// keypoints[2]  = 右眼    (x, y, conf)
// keypoints[3]  = 左耳    (x, y, conf)
// keypoints[4]  = 右耳    (x, y, conf)
// keypoints[5]  = 左肩    (x, y, conf)
// keypoints[6]  = 右肩    (x, y, conf)
// keypoints[7]  = 左肘    (x, y, conf)
// keypoints[8]  = 右肘    (x, y, conf)
// keypoints[9]  = 左腕    (x, y, conf)
// keypoints[10] = 右腕    (x, y, conf)
// keypoints[11] = 左髋    (x, y, conf)
// keypoints[12] = 右髋    (x, y, conf)
// keypoints[13] = 左膝    (x, y, conf)
// keypoints[14] = 右膝    (x, y, conf)
// keypoints[15] = 左踝    (x, y, conf)
// keypoints[16] = 右踝    (x, y, conf)
typedef struct {
    image_rect_t box;                 // 检测框
    float keypoints[17][3];           // 17个关键点 (x, y, 置信度)
    float prop;                       // 检测置信度
    int cls_id;                       // 类别ID (通常是 person=0)
} yolov8_pose_result;

typedef struct {
    int id;
    int count;
    yolov8_pose_result results[OBJ_NUMB_MAX_SIZE1];
} yolov8_pose_result_list;


int post_process(yolov8_pose_context_t *app_ctx, void *outputs, letterbox_t *letter_box, float conf_threshold, float nms_threshold, yolov8_pose_result_list *od_results);

#endif //_RKNN_YOLOV5_DEMO_POSTPROCESS_H_
