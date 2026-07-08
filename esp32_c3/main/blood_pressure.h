/*
 * blood_pressure.h — 示波法电子血压计
 *
 * 硬件:
 *   GPIO3 (LEDC PWM) → 电机气泵  — 充气
 *   GPIO1 (LEDC PWM) → 电磁阀     — 放气
 *   ADS1115 AIN0      → XGZP6847  — 袖带压力
 *
 * 测量流程:
 *   IDLE → INFLATING(充气至 24kPa) → DEFLATING(匀速放气,采集脉搏波) → DONE(示波法计算)
 */

#ifndef BLOOD_PRESSURE_H
#define BLOOD_PRESSURE_H

#include <stdint.h>
#include <stdbool.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#ifdef __cplusplus
extern "C"
{
#endif

    /* ============================================================================
     * 事件组 — bp_task 完成测量后通知 health_task
     * ============================================================================ */

#define BP_EVENT_DONE  (1 << 0) /* 测量完成 (有有效结果) */
#define BP_EVENT_ERROR (1 << 1) /* 测量失败 (阶梯太少等) */
#define BP_EVENT_MASK  (BP_EVENT_DONE | BP_EVENT_ERROR)

    /* ============================================================================
     * 配置参数
     * ============================================================================ */

#define BP_PUMP_GPIO 3  /* 气泵 PWM 引脚 */
#define BP_VALVE_GPIO 1 /* 电磁阀 PWM 引脚 */

#define BP_TARGET_INFLATE_KPA 22.0f /* 充气目标 22kPa (≈165mmHg) */
#define BP_EMERGENCY_MAX_KPA 30.0f  /* 安全上限 30kPa (≈225mmHg) 立刻放气 */
#define BP_STOP_DEFLATE_KPA 2.5f    /* 放气结束 2.5kPa (≈19mmHg) */
#define BP_DEFLATE_RATE_KPAPS 0.333f  /* 放气速率 0.333kPa/s (≈2.5mmHg/s) */
#define BP_INFLATE_DUTY_PCT 30.0f   /* 充气占空比 30% (缓速, 手臂不勒) */

#define BP_SAMPLE_RATE_HZ 50   /* 采样率 50Hz (ADS1115 单次≈10ms) */
#define BP_SAMPLE_PERIOD_MS 20 /* 采样周期 20ms */

#define BP_HPF_CUTOFF_HZ 0.5f /* 高通滤波截止频率 (提取脉搏波) */

/* 示波法特征比率 */
#define BP_SBP_RATIO 0.50f /* 收缩压 = 包络上升段 0.5×峰值处 */
#define BP_DBP_RATIO 0.85f /* 舒张压 = 包络下降段 0.85×峰值处 */

    /* ============================================================================
     * 数据类型
     * ============================================================================ */

    typedef enum
    {
        BP_STATE_IDLE,      /* 空闲 */
        BP_STATE_INFLATING, /* 正在充气 */
        BP_STATE_DEFLATING, /* 放气中 (采集脉搏波) */
        BP_STATE_DONE,      /* 测量完成 */
        BP_STATE_ERROR,     /* 出错 */
    } bp_state_t;

    typedef struct
    {
        float sbp;        /* 收缩压 (高压) mmHg */
        float dbp;        /* 舒张压 (低压) mmHg */
        float map;        /* 平均动脉压 mmHg */
        float heart_rate; /* 心率 bpm */
    } bp_result_t;

    /* ============================================================================
     * 公共 API
     * ============================================================================ */

    /** @brief 初始化血压计 (配置 GPIO3/GPIO1 为 LEDC PWM) */
    void bp_init(void);

    /**
     * @brief 设置事件组句柄 — bp_task 完成/失败时自动设置事件位
     *
     * 调用时机: bp_init() 之后、bp_start() 之前 (通常在 app_main 中调用一次)。
     *
     * @param eg 事件组句柄, 传 NULL 则禁用事件通知
     */
    void bp_set_event_group(EventGroupHandle_t eg);

    /**
     * @brief 测量阶段通知回调 — bp_task 在关键阶段调用, 用于发送 BLE 通知
     *
     * 回调参数: (data, len) — 2 字节通知码, e.g. {0xAB, 0x14}
     * 传 NULL 则禁用阶段通知。
     */
    typedef bool (*bp_notify_cb_t)(uint8_t *data, uint16_t len);
    void bp_set_notify_callback(bp_notify_cb_t cb);

    /** @brief 开始一次血压测量 (内部自动运行状态机) */
    void bp_start(void);

    /** @brief 紧急停止 (快速放气 + 复位) */
    void bp_stop(void);

    /** @brief 获取当前状态 */
    bp_state_t bp_get_state(void);

    /** @brief 获取测量结果 (仅在 BP_STATE_DONE 时有效) */
    bool bp_get_result(bp_result_t *result);

    /* ── 基础测试: 独立控制泵/阀 PWM ── */

    /** @brief 设置气泵 PWM 占空比 (0.0 ~ 100.0) */
    void bp_pump_set(float duty_pct);

    /** @brief 设置电磁阀 PWM 占空比 (0.0 ~ 100.0) */
    void bp_valve_set(float duty_pct);

    /* ── PI 参数动态调节 (蓝牙命令 → 实时生效) ── */
    void bp_pi_set_kp(float kp);
    void bp_pi_set_ki(float ki);
    void bp_pi_set_duty_start(float pct);
    void bp_pi_set_duty_min(float pct);
    void bp_pi_set_duty_max(float pct);
    float bp_pi_get_kp(void);
    float bp_pi_get_ki(void);
    float bp_pi_get_duty(void); /* 当前实际占空比 */

#ifdef __cplusplus
}
#endif

#endif /* BLOOD_PRESSURE_H */
