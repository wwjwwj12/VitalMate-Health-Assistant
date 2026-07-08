/*
 * i2c_bus.h — 通用 I2C 总线抽象层
 *
 * 封装 ESP-IDF i2c_master 驱动, 支持在同一总线上挂载多个 I2C 设备。
 *
 * 用法:
 *   1. i2c_bus_init()           — 初始化 I2C 总线 (调用一次)
 *   2. i2c_bus_add_device()     — 注册设备, 获取设备句柄
 *   3. i2c_bus_read_reg16() 等  — 通过设备句柄读写寄存器
 */

#ifndef I2C_BUS_H
#define I2C_BUS_H

#include "esp_err.h"
#include "driver/i2c_master.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ============================================================================
 * 默认引脚 & 参数 (可按实际硬件在调用 i2c_bus_init 时覆盖)
 * ============================================================================ */

#define I2C_BUS_DEFAULT_PORT        I2C_NUM_0       /* 默认 I2C 端口 */
#define I2C_BUS_DEFAULT_SDA_GPIO    8               /* 默认 SDA (GPIO8) */
#define I2C_BUS_DEFAULT_SCL_GPIO    9               /* 默认 SCL (GPIO9) */
#define I2C_BUS_DEFAULT_FREQ_HZ     100000          /* 默认 100kHz */
#define I2C_BUS_DEFAULT_TIMEOUT_MS  100             /* 默认超时 */

/* ============================================================================
 * 公共 API
 * ============================================================================ */

/**
 * @brief 初始化 I2C 总线
 *
 * 整个系统只需调用一次。第二个设备挂载时不需要再调用。
 *
 * @param port     I2C 端口号 (I2C_NUM_0 / I2C_NUM_1)
 * @param sda_gpio SDA 引脚
 * @param scl_gpio SCL 引脚
 * @param freq_hz  时钟频率 (通常 100000 或 400000)
 * @return         ESP_OK 成功
 */
esp_err_t i2c_bus_init(i2c_port_t port, int sda_gpio, int scl_gpio,
                       uint32_t freq_hz);

/**
 * @brief 反初始化 I2C 总线, 释放所有资源
 */
esp_err_t i2c_bus_deinit(void);

/**
 * @brief 向 I2C 总线添加一个设备
 *
 * @param dev_addr_7bit 7 位设备地址 (如 0x18)
 * @param handle        输出: 设备句柄, 后续操作使用
 * @return              ESP_OK 成功
 */
esp_err_t i2c_bus_add_device(uint8_t dev_addr_7bit,
                             i2c_master_dev_handle_t *handle);

/**
 * @brief 从总线移除一个设备
 */
esp_err_t i2c_bus_remove_device(i2c_master_dev_handle_t handle);

/**
 * @brief 读设备寄存器 (任意长度)
 *
 * @param handle 设备句柄
 * @param reg    寄存器地址
 * @param data   输出缓冲
 * @param len    读取长度 (字节)
 * @return       ESP_OK 成功
 */
esp_err_t i2c_bus_read_reg(i2c_master_dev_handle_t handle,
                           uint8_t reg, uint8_t *data, size_t len);

/**
 * @brief 写设备寄存器 (任意长度)
 *
 * @param handle 设备句柄
 * @param reg    寄存器地址
 * @param data   写入数据
 * @param len    写入长度 (字节)
 * @return       ESP_OK 成功
 */
esp_err_t i2c_bus_write_reg(i2c_master_dev_handle_t handle,
                            uint8_t reg, const uint8_t *data, size_t len);

/**
 * @brief 读设备寄存器 (16 位值, 低字节在前)
 *
 * 适用于 GD60914 等大多数传感器的寄存器读取模式。
 * I2C 时序: START → WRITE(addr+w) → reg → REPEATED START → READ(addr+r) → data[2] → STOP
 *
 * @param handle 设备句柄
 * @param reg    寄存器地址
 * @param val    输出: 16 位值
 * @return       ESP_OK 成功
 */
esp_err_t i2c_bus_read_reg16(i2c_master_dev_handle_t handle,
                             uint8_t reg, uint16_t *val);

/**
 * @brief 写设备寄存器 (16 位值, 低字节在前)
 */
esp_err_t i2c_bus_write_reg16(i2c_master_dev_handle_t handle,
                              uint8_t reg, uint16_t val);

/**
 * @brief 获取 I2C 总线句柄 (高级用法, 直接操作 ESP-IDF API)
 */
i2c_master_bus_handle_t i2c_bus_get_handle(void);

/**
 * @brief 扫描 I2C 总线上的所有设备
 *
 * 遍历 7-bit 地址 1~127, 发送写请求检测 ACK 应答。
 * 输出所有已发现的设备地址到日志。
 *
 * @return 发现的设备数量
 */
int i2c_bus_scan(void);

#ifdef __cplusplus
}
#endif

#endif /* I2C_BUS_H */
