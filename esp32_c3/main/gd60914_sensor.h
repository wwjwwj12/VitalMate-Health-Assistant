/*
 * gd60914_sensor.h — GD60914 高精度数字式红外温度传感器 驱动
 *
 * 参考: GooDeTek GD60914 Datasheet
 * 通信: I2C, 7-bit 地址 0x18 (挂载在 i2c_bus 通用总线上)
 *
 * 测量模式:
 *   - 手腕体温模式 (用户需求)
 *   - 额头体温模式
 *   - 物体温度模式
 *   - 环境温度模式
 *
 * 依赖: i2c_bus.h — 需先调用 i2c_bus_init() 初始化总线
 */

#ifndef GD60914_SENSOR_H
#define GD60914_SENSOR_H

#include "esp_err.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * GD60914 器件参数
 * ============================================================================ */

#define GD60914_I2C_ADDR_7BIT     0x18    /* 7 位 I2C 设备地址 */

/* ============================================================================
 * 寄存器定义
 * ============================================================================ */

/* 模式选择 */
#define GD60914_REG_FOREHEAD_MODE     0x80    /* 额头模式 (读返回 0x8080) */
#define GD60914_REG_WRIST_MODE        0x81    /* 手腕模式 (读返回 0x8181) */

/* 测量触发 & 温度数据 */
#define GD60914_REG_BODY_TEMP_TRIG    0x1A    /* 体温测量触发 (读返回 0x55AA) */
#define GD60914_REG_AMBIENT_TRIG      0x1E    /* 环境温度触发 */
#define GD60914_REG_OBJECT_TRIG       0x1F    /* 物体温度触发 */
#define GD60914_REG_TEMP_DATA         0x1C    /* 温度数据寄存器 (16-bit) */

/* 校准指令 (仅供生产) */
#define GD60914_REG_CAL_35C           0x58    /* 35℃ 黑体校准, 等待 2s */
#define GD60914_REG_CAL_42C           0x62    /* 42℃ 黑体校准, 等待 2s */
#define GD60914_REG_CAL_CLEAR         0x59    /* 清除校准数据, 等待 0.5s */

/* 协议常量 */
#define GD60914_RESP_MODE_ACK         0x8080
#define GD60914_RESP_MODE_WRIST       0x8181
#define GD60914_RESP_TRIG_ACK         0x55AA

/* 延时 (毫秒) */
#define GD60914_DELAY_MEASURE_MS      500
#define GD60914_DELAY_CAL_MS          2000
#define GD60914_DELAY_CAL_CLEAR_MS    500

/* ============================================================================
 * 数据类型
 * ============================================================================ */

/** @brief 测量模式 */
typedef enum {
    GD60914_MODE_WRIST    = 0,   /* 手腕体温 */
    GD60914_MODE_FOREHEAD,       /* 额头体温 */
    GD60914_MODE_OBJECT,         /* 物体温度 */
    GD60914_MODE_AMBIENT,        /* 环境温度 */
} gd60914_mode_t;

/* ============================================================================
 * 公共 API
 * ============================================================================ */

/**
 * @brief 初始化传感器 (注册到 I2C 总线)
 *
 * 前提: 已调用 i2c_bus_init() 初始化 I2C 总线。
 *
 * @return ESP_OK 成功
 */
esp_err_t gd60914_sensor_init(void);

/**
 * @brief 执行一次温度测量 (设模式 + 触发 + 等待 + 读)
 */
esp_err_t gd60914_measure(gd60914_mode_t mode, float *temperature_c);

/**
 * @brief 快速连续测量 — 设一次模式, 连续触发 N 次, 用于滤波
 *
 * 比反复调用 gd60914_measure() 快 ~30%, 省去每次的模式设置开销。
 *
 * @param mode   测量模式
 * @param count  采集次数 (1~10)
 * @param out    输出数组 (至少 count 个 float)
 * @return       实际成功采集的次数
 */
int gd60914_measure_burst(gd60914_mode_t mode, int count, float *out);

/**
 * @brief 将传感器原始值 (uint16_t) 转换为摄氏温度
 */
float gd60914_raw_to_celsius(uint16_t raw);

#ifdef __cplusplus
}
#endif

#endif /* GD60914_SENSOR_H */
