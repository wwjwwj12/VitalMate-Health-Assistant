/*
 * ads1115.h — ADS1115 4 通道 16 位 ADC 驱动
 *
 * I2C 接口, 挂载在 i2c_bus 通用总线上 (与 GD60914 共享)。
 *
 * 通道分配:
 *   AIN0 → XGZP6847 气压传感器 (经 R3=1.2k / R4=6.8k 分压)
 *   AIN1 → 12V 锂电池电量    (经 R1=10k  / R2=3.3k 分压)
 *
 * 分压原因: XGZP6847 最大输出 3.75V, ADS1115 供电 3.3V, 输入不能超 VDD。
 */

#ifndef ADS1115_H
#define ADS1115_H

#include "esp_err.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* ============================================================================
     * 硬件参数
     * ============================================================================ */

#define ADS1115_I2C_ADDR_7BIT 0x48 /* ADDR 接 GND */

/* ── 电池分压: 12V → AIN1 (R1=10k 上, R2=1.38 下) ── */
#define ADS1115_BATT_R_TOP_OHM 100000.0f
#define ADS1115_BATT_R_BOT_OHM 18000.0f
/* V_batt = V_ain1 × (R_top + R_bot) / R_bot */
#define ADS1115_BATT_DIV_RATIO ((ADS1115_BATT_R_TOP_OHM + ADS1115_BATT_R_BOT_OHM) / ADS1115_BATT_R_BOT_OHM) /* ≈ 4.0303 */

/* ── 气压传感器分压: XGZP6847 → AIN0 (R3=1.2k 上, R4=6.8k 下) ── */
#define ADS1115_PRES_R_TOP_OHM 1200.0f
#define ADS1115_PRES_R_BOT_OHM 6800.0f
/* V_sensor = V_ain0 × (R_top + R_bot) / R_bot */
#define ADS1115_PRES_DIV_RATIO ((ADS1115_PRES_R_TOP_OHM + ADS1115_PRES_R_BOT_OHM) / ADS1115_PRES_R_BOT_OHM) /* ≈ 1.1765 */

/* ADS1115 PGA: ±4.096V, 1 LSB = 0.125mV */
#define ADS1115_FS_VOLTAGE 4.096f
#define ADS1115_MAX_CODE 32767.0f

/* 通道号 */
#define ADS1115_CHANNEL_XGZP6847 0 /* AIN0 — 气压传感器 */
#define ADS1115_CHANNEL_BATTERY 1  /* AIN1 — 电池电量 */

    /* ============================================================================
     * XGZP6847 气压传感器 校准
     * ============================================================================
     *
     * 校准流程:
     *   1. 传感器置于 0 Pa 环境 → 调用 ads1115_calibrate_zero()
     *   2. 传感器置于 40kPa 环境 → 调用 ads1115_calibrate_full()
     *   3. 校准值自动用于后续 ads1115_read_pressure() 计算
     *   4. ads1115_calibrate_reset() 恢复出厂默认值
     */

#define XGZP6847_RANGE_KPA 40.0f   /* 量程 40kPa */
#define XGZP6847_RANGE_PA 40000.0f /* 量程 40000Pa */

/* 出厂默认校准值 (mV) */
#define XGZP6847_DEFAULT_V0_MV 160.0f
#define XGZP6847_DEFAULT_V40_MV 3750.0f

    /* ============================================================================
     * 滑动平均滤波器 参数
     * ============================================================================ */

#define ADS1115_FILTER_WINDOW 8 /* 滤波窗口大小 */

    /* ============================================================================
     * 公共 API
     * ============================================================================ */

    esp_err_t ads1115_init(void);

    /** @brief 启动连续转换模式 (之后用 ads1115_read_cont 快速读取, 无延迟) */
    esp_err_t ads1115_start_continuous(uint8_t channel);

    /** @brief 停止连续转换模式, 切回单次转换 */
    esp_err_t ads1115_stop_continuous(uint8_t channel);

    /** @brief 读连续模式下的最新转换值 (≈1ms, 不等 ADC) */
    esp_err_t ads1115_read_continuous(int16_t *raw);

    /**
     * @brief 读取原始 ADC 值 (16 位有符号)
     */
    esp_err_t ads1115_read_raw(uint8_t channel, int16_t *raw);

    /**
     * @brief 读取 AINx 引脚电压 (单位: V, 未乘分压比)
     */
    esp_err_t ads1115_read_voltage(uint8_t channel, float *voltage);

    /**
     * @brief 读电池真实电压 (已乘分压比)
     */
    esp_err_t ads1115_read_battery(float *battery_v);

    /**
     * @brief 读取气压值 (Pa)
     *
     * 内部流程: 8 次滑动平均 → 电压换算 → 乘分压比 → map(0~40kPa)
     * 使用 ads1115_calibrate_xxx() 设定的校准值。
     *
     * @param pressure_pa 输出: 气压值 (Pa), 0~40000
     */
    esp_err_t ads1115_read_pressure(float *pressure_pa);

    /* ── 校准 ── */

    /**
     * @brief 零点校准: 记录当前传感器电压为 0 Pa 对应值
     *
     * 使用: 传感器置于大气压(或抽真空 0Pa)环境, 调用此函数。
     */
    esp_err_t ads1115_calibrate_zero(void);

    /**
     * @brief 满量程校准: 记录当前传感器电压为 40kPa 对应值
     *
     * 使用: 传感器置于 40kPa 标准压力环境, 调用此函数。
     */
    esp_err_t ads1115_calibrate_full(void);

    /**
     * @brief 恢复出厂默认校准值 (160mV / 3750mV)
     */
    void ads1115_calibrate_reset(void);

    /**
     * @brief 查看当前校准值
     */
    void ads1115_calibrate_get(float *v0_mv, float *v40_mv);

    float ads1115_raw_to_voltage(int16_t raw);

#ifdef __cplusplus
}
#endif

#endif /* ADS1115_H */
