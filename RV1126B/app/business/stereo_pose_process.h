#ifndef _STEREO_POSE_PROCESS_H_
#define _STEREO_POSE_PROCESS_H_

#include "event_bus.h"

// 初始化：订阅 AI_POSE_UPDATED 事件，进行立体匹配处理
void stereo_pose_process_init(void);

#endif
