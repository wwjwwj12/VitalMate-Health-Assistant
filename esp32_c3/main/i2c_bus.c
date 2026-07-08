/*
 * i2c_bus.c — 通用 I2C 总线抽象层 实现
 *
 * 基于 ESP-IDF v5.x i2c_master 驱动封装。
 * 支持多设备共享同一 I2C 总线。
 */

#include "i2c_bus.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "I2C_BUS";

/* ── 内部状态 ── */
static i2c_master_bus_handle_t s_bus_handle = NULL;   /* I2C 总线句柄 */
static uint32_t               s_bus_freq_hz = 0;       /* 总线时钟频率 */
static bool                   s_initialized  = false;   /* 是否已初始化 */

/* ============================================================================
 * 总线初始化 & 反初始化
 * ============================================================================ */

esp_err_t i2c_bus_init(i2c_port_t port, int sda_gpio, int scl_gpio,
                       uint32_t freq_hz)
{
    if (s_initialized) {
        ESP_LOGW(TAG, "I2C 总线已初始化, 跳过");
        return ESP_OK;
    }

    i2c_master_bus_config_t bus_cfg = {
        .i2c_port     = port,
        .sda_io_num   = sda_gpio,
        .scl_io_num   = scl_gpio,
        .clk_source   = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };

    esp_err_t ret = i2c_new_master_bus(&bus_cfg, &s_bus_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "I2C 总线初始化失败: %s", esp_err_to_name(ret));
        return ret;
    }

    s_bus_freq_hz = freq_hz;  /* 保存频率, 后续 add_device 使用 */
    s_initialized = true;
    ESP_LOGI(TAG, "I2C 总线初始化成功 (port=%d, SDA=GPIO%d, SCL=GPIO%d, %luHz)",
             port, sda_gpio, scl_gpio, freq_hz);
    return ESP_OK;
}

esp_err_t i2c_bus_deinit(void)
{
    if (!s_initialized) {
        return ESP_OK;
    }

    if (s_bus_handle != NULL) {
        esp_err_t ret = i2c_del_master_bus(s_bus_handle);
        if (ret != ESP_OK) {
            ESP_LOGW(TAG, "删除 I2C 总线失败: %s", esp_err_to_name(ret));
        }
        s_bus_handle = NULL;
    }

    s_bus_freq_hz = 0;
    s_initialized = false;
    ESP_LOGI(TAG, "I2C 总线已反初始化");
    return ESP_OK;
}

/* ============================================================================
 * 设备管理
 * ============================================================================ */

esp_err_t i2c_bus_add_device(uint8_t dev_addr_7bit,
                             i2c_master_dev_handle_t *handle)
{
    if (!s_initialized || s_bus_handle == NULL) {
        ESP_LOGE(TAG, "I2C 总线未初始化, 请先调用 i2c_bus_init()");
        return ESP_ERR_INVALID_STATE;
    }
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address  = dev_addr_7bit,
        .scl_speed_hz    = s_bus_freq_hz,   /* 使用 init 时设定的频率 */
    };

    esp_err_t ret = i2c_master_bus_add_device(s_bus_handle, &dev_cfg, handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "添加 I2C 设备失败 (addr=0x%02X): %s",
                 dev_addr_7bit, esp_err_to_name(ret));
        return ret;
    }

    ESP_LOGI(TAG, "I2C 设备已注册 (7-bit addr=0x%02X, %luHz)",
             dev_addr_7bit, s_bus_freq_hz);
    return ESP_OK;
}

esp_err_t i2c_bus_remove_device(i2c_master_dev_handle_t handle)
{
    if (handle == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    return i2c_master_bus_rm_device(handle);
}

/* ============================================================================
 * 寄存器读写
 * ============================================================================ */

esp_err_t i2c_bus_read_reg(i2c_master_dev_handle_t handle,
                           uint8_t reg, uint8_t *data, size_t len)
{
    if (handle == NULL || data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * i2c_master_transmit_receive() 自动完成:
     *   START → 写(设备地址+w + reg) → REPEATED START → 读(设备地址+r + data[len]) → STOP
     */
    esp_err_t ret = i2c_master_transmit_receive(
        handle, &reg, 1, data, len, I2C_BUS_DEFAULT_TIMEOUT_MS);

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "读寄存器 0x%02X 失败: %s", reg, esp_err_to_name(ret));
    }
    return ret;
}

esp_err_t i2c_bus_write_reg(i2c_master_dev_handle_t handle,
                            uint8_t reg, const uint8_t *data, size_t len)
{
    if (handle == NULL || data == NULL || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    /*
     * 组装写入缓冲: [寄存器地址][数据...]
     * i2c_master_transmit() 发送: START → 写(设备地址+w + reg + data[len]) → STOP
     */
    size_t buf_len = 1 + len;
    uint8_t *buf = (uint8_t *)malloc(buf_len);
    if (buf == NULL) {
        ESP_LOGE(TAG, "malloc 失败");
        return ESP_ERR_NO_MEM;
    }

    buf[0] = reg;
    memcpy(buf + 1, data, len);

    esp_err_t ret = i2c_master_transmit(
        handle, buf, buf_len, I2C_BUS_DEFAULT_TIMEOUT_MS);

    free(buf);

    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "写寄存器 0x%02X 失败: %s", reg, esp_err_to_name(ret));
    }
    return ret;
}

/* ============================================================================
 * 16 位寄存器读写 (便捷封装)
 * ============================================================================ */

esp_err_t i2c_bus_read_reg16(i2c_master_dev_handle_t handle,
                             uint8_t reg, uint16_t *val)
{
    uint8_t rx[2] = {0};

    esp_err_t ret = i2c_bus_read_reg(handle, reg, rx, 2);
    if (ret != ESP_OK) {
        return ret;
    }

    /* 大多数传感器 (含 GD60914) 返回顺序: 低字节在前, 高字节在后 */
    *val = ((uint16_t)rx[1] << 8) | rx[0];
    return ESP_OK;
}

esp_err_t i2c_bus_write_reg16(i2c_master_dev_handle_t handle,
                              uint8_t reg, uint16_t val)
{
    uint8_t tx[2] = {
        (uint8_t)(val & 0xFF),         /* 低字节 */
        (uint8_t)((val >> 8) & 0xFF),   /* 高字节 */
    };
    return i2c_bus_write_reg(handle, reg, tx, 2);
}

/* ============================================================================
 * 高级接口
 * ============================================================================ */

i2c_master_bus_handle_t i2c_bus_get_handle(void)
{
    return s_bus_handle;
}

/* ============================================================================
 * I2C 总线扫描 — 诊断用
 * ============================================================================ */

int i2c_bus_scan(void)
{
    if (!s_initialized || s_bus_handle == NULL) {
        ESP_LOGE(TAG, "I2C 总线未初始化, 无法扫描");
        return -1;
    }

    int found = 0;
    ESP_LOGI(TAG, "========== I2C 总线扫描开始 (SDA=GPIO%d, SCL=GPIO%d, %luHz) ==========",
             I2C_BUS_DEFAULT_SDA_GPIO, I2C_BUS_DEFAULT_SCL_GPIO, s_bus_freq_hz);

    for (uint8_t addr = 1; addr < 128; addr++) {
        /*
         * i2c_master_probe() 发送 START + 设备地址(W) + STOP
         * 如果设备存在 (ACK), 返回 ESP_OK
         */
        esp_err_t ret = i2c_master_probe(s_bus_handle, addr,
                                          I2C_BUS_DEFAULT_TIMEOUT_MS);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "  ✓ 发现设备: 0x%02X (7-bit)", addr);
            found++;
        }
        /* 忽略 ESP_ERR_NOT_FOUND (无设备, 正常) */
    }

    if (found == 0) {
        ESP_LOGW(TAG, "  ✗ 未发现任何 I2C 设备!");
        ESP_LOGW(TAG, "  ┌─────────────────────────────────────────┐");
        ESP_LOGW(TAG, "  │ 排查步骤:                               │");
        ESP_LOGW(TAG, "  │ 1. 万用表量 VDD-GND 电压 (需 2.4~3.6V)   │");
        ESP_LOGW(TAG, "  │ 2. SDA↔GPIO%d, SCL↔GPIO%d 是否接反       │",
                 I2C_BUS_DEFAULT_SDA_GPIO, I2C_BUS_DEFAULT_SCL_GPIO);
        ESP_LOGW(TAG, "  │ 3. 模块是否 UART 版? (看丝印/问卖家)     │");
        ESP_LOGW(TAG, "  │ 4. SDA/SCL 需外接 4.7kΩ 上拉到 3.3V      │");
        ESP_LOGW(TAG, "  └─────────────────────────────────────────┘");
    }

    ESP_LOGI(TAG, "========== 扫描结束, 共发现 %d 个设备 ==========", found);
    return found;
}
