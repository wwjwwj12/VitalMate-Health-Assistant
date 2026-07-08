/*
 * mks142_sensor.h — MKS142 智能健康监测模块 UART 驱动
 *
 * 协议: UART 38400-8-N-1, 小端模式
 * 接线: ESP32 TX(GPIO21) → 模块 RX
 *       ESP32 RX(GPIO20) → 模块 TX
 *
 * 功能:
 *   - 采集开/关 (0x8A / 0x88): 开启后每 1.28s 回传 88 字节实时数据包
 *   - 休眠开/关 (0x98 / 0x00): 低功耗模式
 */

#ifndef MKS142_SENSOR_H
#define MKS142_SENSOR_H

#include "esp_err.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C"
{
#endif

    /* ============================================================================
     * UART 配置
     * ============================================================================ */

#define MKS142_UART_PORT UART_NUM_1 /* 不与 console 冲突 */
#define MKS142_UART_BAUD 38400
/*
 * 为什么不用 GPIO21?
 *   GPIO21 是 UART0 默认 TX 脚, bootloader 启动时会通过它输出诊断信息,
 *   模块收到这些乱码直接宕机, 后面再发 0x8A 也无济于事。
 *   GPIO4/5 在启动过程中完全静默, 模块不会收到任何垃圾数据。
 */
#define MKS142_UART_TX_PIN 4  /* ESP32 TX(GPIO4) → 模块 RX */
#define MKS142_UART_RX_PIN 5  /* ESP32 RX(GPIO5) → 模块 TX */
#define MKS142_UART_RX_BUF_SIZE (1024)
#define MKS142_UART_TX_BUF_SIZE (256)

    /* ============================================================================
     * 指令定义
     * ============================================================================ */

#define MKS142_CMD_COLLECT_START 0x8A /* 采集开 (工作) */
#define MKS142_CMD_COLLECT_STOP 0x88  /* 采集关 (待机) */
#define MKS142_CMD_SLEEP_ON 0x98      /* 休眠开 */
#define MKS142_CMD_SLEEP_OFF 0x00     /* 休眠关 (唤醒) */

    /* ============================================================================
     * 实时数据包结构 (88 字节, 每 1.28s 一包)
     * ============================================================================ */

#define MKS142_PACKET_SIZE 88     /* 实时包总长度 */
#define MKS142_PACKET_HEADER 0xFF /* 数据包头标识 */
#define MKS142_WAVEFORM_LEN 64    /* 心律波形采样点数 */

    typedef struct
    {
        uint8_t header;                       /* [0]   数据头, 固定 0xFF       */
        int8_t waveform[MKS142_WAVEFORM_LEN]; /* [1-64] 心律波形数据       */
        uint8_t heart_rate;                   /* [65]  心率 (bpm)              */
        uint8_t blood_oxygen;                 /* [66]  血氧饱和度 (%)          */
        uint8_t microcirculation;             /* [67]  微循环                  */
        uint8_t fatigue;                      /* [68]  疲劳指数 (rsv[0])       */
        uint8_t reserved[3];                  /* [69-71] 保留 (rsv[1-3])      */
        uint8_t systolic_bp;                  /* [72]  收缩压 (rsv[4])        */
        uint8_t diastolic_bp;                 /* [73]  舒张压 (低压)           */
        uint8_t cardiac_output;               /* [74]  心输出量                */
        uint8_t peripheral_resistance;        /* [75]  外周阻力                */
        uint8_t sdn;                          /* [76]  心率变异性 SDNN         */
        uint8_t rmsd;                         /* [77]  心率变异性 RMSSD        */
        uint8_t nn50;                         /* [78]  心率变异性 NN50         */
        uint8_t pnn50;                        /* [79]  心率变异性 PNN50        */
        uint8_t hrv_ra[6];                    /* [80-85] 心率变异性 r 间期     */
        uint8_t reserved2[2];                 /* [86-87] 保留                  */
    } __attribute__((packed)) mks142_packet_t;

    /* ============================================================================
     * 公共 API
     * ============================================================================ */

    /**
     * @brief 初始化 MKS142 传感器 UART
     *
     * @return ESP_OK 成功
     */
    esp_err_t mks142_sensor_init(void);

    /**
     * @brief 反初始化, 释放 UART 资源
     */
    esp_err_t mks142_sensor_deinit(void);

    /**
     * @brief 发送采集开指令 (0x8A)
     *
     * 模块收到后开始每 1.28s 回传 88 字节实时数据包。
     */
    void mks142_collect_start(void);

    /**
     * @brief 发送采集关指令 (0x88)
     */
    void mks142_collect_stop(void);

    /**
     * @brief 发送休眠开指令 (0x98)
     *
     * 模块进入低功耗模式。
     */
    void mks142_sleep_enter(void);

    /**
     * @brief 发送唤醒指令 (0x00)
     *
     * 唤醒后可直接发送采集指令恢复工作。
     */
    void mks142_sleep_exit(void);

    /**
     * @brief 读取一包实时数据 (阻塞, 自动同步帧头 0xFF)
     *
     * @param packet 输出: 解析后的数据包
     * @param timeout_ms 超时时间 (毫秒), 建议 >= 2000
     * @return ESP_OK 成功, ESP_ERR_TIMEOUT 超时
     */
    esp_err_t mks142_read_packet(mks142_packet_t *packet, uint32_t timeout_ms);

    /**
     * @brief 侦听 UART 原始数据 (调试用)
     *
     * 持续读取 duration_ms 毫秒, 打印所有收到的原始字节。
     * 不发送任何指令 — 用于验证接线是否正确。
     *
     * @param duration_ms 侦听时长 (毫秒)
     */
    void mks142_dump_raw(uint32_t duration_ms);

    /**
     * @brief 打印数据包关键字段到日志 (心率/血氧/血压等)
     */
    void mks142_print_packet(const mks142_packet_t *packet);

#ifdef __cplusplus
}
#endif

#endif /* MKS142_SENSOR_H */
