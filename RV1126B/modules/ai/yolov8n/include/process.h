#ifndef _RKNN_YOLOV8_DEMO_POSTPROCESS_H_
#define _RKNN_YOLOV8_DEMO_POSTPROCESS_H_

#include <stdint.h>
#include <vector>
#include "rknn_api.h"
#include "common.h"
#include "image_utils.h"
#include "yolov8.h"

#define OBJ_NAME_MAX_SIZE 64
#define OBJ_NUMB_MAX_SIZE 128
#define OBJ_CLASS_NUM 2
#define NMS_THRESH 0.45
#define BOX_THRESH 0.25

// class yolov8_context_t;

typedef struct {
    image_rect_t box;   // 检测框坐标
    float prop;         // 置信度 (0~1)
    int cls_id;         // 类别ID
} yolov8_result;

typedef struct {
    int id;                                     // 保留字段（通常不用）
    int count;                                  // 实际检测到的物体数量
    yolov8_result results[OBJ_NUMB_MAX_SIZE];  // 检测结果数组
} yolov8_result_list;


int post_process(yolov8_context_t *app_ctx, void *outputs, letterbox_t *letter_box, float conf_threshold, float nms_threshold, yolov8_result_list *od_results);

#endif //_RKNN_YOLOV8_DEMO_POSTPROCESS_H_
