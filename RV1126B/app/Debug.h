#ifndef _DEBUG_H_
#define _DEBUG_H_

#include <iostream>

// ==================== 喝水功能时间单位 ====================
// 取消注释则间隔单位变为秒（调试用），注释则使用分钟（正常运行）
  //#define DRINK_INTERVAL_SECONDS

// ==================== 久坐功能时间单位 ====================
// 取消注释则: 间隔=30秒, 起身判定=3秒 (调试用)
// 注释则:     间隔=30分钟, 起身判定=30秒 (正常运行)
//#define SEDENTARY_INTERVAL_SECONDS

// ==================== 调试总开关 ====================
// 取消注释以开启对应模块的调试输出

// #define DEBUG_DRINK        // 喝水功能（DrinkManager + 视觉检测）
// #define DEBUG_SHARE_DATA   // SharedData 所有接口
// #define DEBUG_SEDENTARY      // 久坐提醒 (检测 + 状态机)
//  #define DEBUG_ASR          // 云端 ASR (提交/轮询/下载)

// ==================== 蓝牙调试宏 ====================
#ifdef DEBUG_BEL
  #define BLE_LOG(fmt, ...)  printf("[BLE] " fmt "\n", ##__VA_ARGS__)
  #define BLE_WARN(fmt, ...) printf("[BLE/WARN] " fmt "\n", ##__VA_ARGS__)
  #define BLE_ERR(fmt, ...)  printf("[BLE/ERR] " fmt "\n", ##__VA_ARGS__)
#else
  #define BLE_LOG(fmt, ...)
  #define BLE_WARN(fmt, ...)
  #define BLE_ERR(fmt, ...)
#endif


// ==================== 喝水调试宏 ====================
#ifdef DEBUG_DRINK
  #define D_DRINK(msg) std::cout << "[Drink] " << msg << std::endl
#else
  #define D_DRINK(msg)
#endif

// ==================== 久坐调试宏 ====================
#ifdef DEBUG_SEDENTARY
  #define D_SEDENT(fmt, ...) printf("[久坐] " fmt "\n", ##__VA_ARGS__)
  #define D_SEDENT_DETECT(fmt, ...) printf("[久坐/检测] " fmt "\n", ##__VA_ARGS__)
#else
  #define D_SEDENT(fmt, ...)
  #define D_SEDENT_DETECT(fmt, ...)
#endif

// ==================== 云端 ASR 调试宏 ====================
#ifdef DEBUG_ASR
  #define D_ASR(fmt, ...) printf("[ASR] " fmt "\n", ##__VA_ARGS__)
#else
  #define D_ASR(fmt, ...)
#endif

// ==================== SharedData 调试宏 ====================
#ifdef DEBUG_SHARE_DATA
  #define DEBUG_SHARE_POSE
  #define DEBUG_SHARE_OD
  #define DEBUG_SHARE_DRINK
  #define DEBUG_SHARE_TIME
  #define DEBUG_SHARE_UI
#endif

#ifdef DEBUG_SHARE_POSE
  #define SD_DEBUG_POSE(msg)  std::cout << "[SD::POSE] " << msg << std::endl
#else
  #define SD_DEBUG_POSE(msg)
#endif

#ifdef DEBUG_SHARE_OD
  #define SD_DEBUG_OD(msg)    std::cout << "[SD::OD]   " << msg << std::endl
#else
  #define SD_DEBUG_OD(msg)
#endif

#ifdef DEBUG_SHARE_DRINK
  #define SD_DEBUG_DRINK(msg) std::cout << "[SD::DRINK]" << msg << std::endl
#else
  #define SD_DEBUG_DRINK(msg)
#endif

#ifdef DEBUG_SHARE_TIME
  #define SD_DEBUG_TIME(msg)  std::cout << "[SD::TIME] " << msg << std::endl
#else
  #define SD_DEBUG_TIME(msg)
#endif

#ifdef DEBUG_SHARE_UI
  #define SD_DEBUG_UI(msg)    std::cout << "[SD::UI]   " << msg << std::endl
#else
  #define SD_DEBUG_UI(msg)
#endif

#endif // _DEBUG_H_
