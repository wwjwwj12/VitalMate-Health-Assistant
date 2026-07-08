/*
 * ads1115.c — ADS1115 16 位 ADC 驱动实现
 *
 * 注意: ADS1115 是 MSB 优先 (大端), 与 i2c_bus 的 LSB 默认不同。
 *       所有多字节读写需手动处理字节序。
 *
 * 配置: 单次转换, PGA=±4.096V, 128SPS, 禁用比较器
 */

#include "ads1115.h"
#include "i2c_bus.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "ADS1115";

/* ── 运行时校准值 (初始化为出厂默认) ── */
static float s_cal_v0_mv  = XGZP6847_DEFAULT_V0_MV;   /* 零点电压 mV */
static float s_cal_v40_mv = XGZP6847_DEFAULT_V40_MV;  /* 满量程电压 mV */

#define ADS1115_REG_CONVERSION  0x00
#define ADS1115_REG_CONFIG      0x01

/*
 * 配置字 (16-bit MSB):
 *   OS=1 | MUX[2:0] | PGA=001(±4.096V) | MODE=1(单次) |
 *   DR=100(128SPS) | COMP=000 | COMP_QUE=11(禁用)
 */
/* 连续模式 (MODE=0): 写一次配置后 ADC 自动连续转换, 每次只读结果 */
#define ADS1115_CONFIG_CONT_CH0  0x4383  /* AIN0 连续 */
#define ADS1115_CONFIG_CONT_CH1  0x5383  /* AIN1 连续 */

/* 单次模式 (MODE=1) */
#define ADS1115_CONFIG_CH0      0xC383  /* AIN0 vs GND */
#define ADS1115_CONFIG_CH1      0xD383  /* AIN1 vs GND */
#define ADS1115_CONFIG_CH2      0xE383  /* AIN2 vs GND */
#define ADS1115_CONFIG_CH3      0xF383  /* AIN3 vs GND */

static const uint16_t s_config_map[4] = {
    ADS1115_CONFIG_CH0, ADS1115_CONFIG_CH1,
    ADS1115_CONFIG_CH2, ADS1115_CONFIG_CH3,
};

static i2c_master_dev_handle_t s_dev_handle = NULL;

/* ============================================================================
 * 内部: ADS1115 专用读写 (MSB 优先)
 * ============================================================================ */

static esp_err_t ads1115_write_config(uint16_t config_msb)
{
    uint8_t buf[2] = {
        (uint8_t)((config_msb >> 8) & 0xFF),     /* MSB */
        (uint8_t)(config_msb & 0xFF),             /* LSB */
    };
    return i2c_bus_write_reg(s_dev_handle, ADS1115_REG_CONFIG, buf, 2);
}

static esp_err_t ads1115_read_conversion(int16_t *raw)
{
    uint8_t buf[2] = {0};
    esp_err_t ret = i2c_bus_read_reg(s_dev_handle,
                                      ADS1115_REG_CONVERSION, buf, 2);
    if (ret != ESP_OK) return ret;
    /* ADS1115 MSB first: buf[0]=高字节, buf[1]=低字节 */
    *raw = (int16_t)(((uint16_t)buf[0] << 8) | buf[1]);
    return ESP_OK;
}

/* ============================================================================
 * 初始化
 * ============================================================================ */

esp_err_t ads1115_init(void)
{
    esp_err_t ret = i2c_bus_add_device(ADS1115_I2C_ADDR_7BIT, &s_dev_handle);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "ADS1115 设备注册失败");
        return ret;
    }
    ESP_LOGI(TAG, "ADS1115 初始化完成 (addr=0x%02X, PGA=±4.096V, 128SPS)",
             ADS1115_I2C_ADDR_7BIT);
    return ESP_OK;
}

/* ============================================================================
 * 读取原始值
 * ============================================================================ */

esp_err_t ads1115_read_raw(uint8_t channel, int16_t *raw)
{
    if (s_dev_handle == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (channel > 3 || raw == NULL) {
        return ESP_ERR_INVALID_ARG;
    }

    /* 写配置 → 等转换(128SPS≈8ms, 留 10ms) → 读结果 */
    esp_err_t ret = ads1115_write_config(s_config_map[channel]);
    if (ret != ESP_OK) return ret;

    vTaskDelay(pdMS_TO_TICKS(10));

    ret = ads1115_read_conversion(raw);
    if (ret != ESP_OK) return ret;

    ESP_LOGD(TAG, "Ch%d raw=%d", channel, *raw);
    return ESP_OK;
}

/* ============================================================================
 * 电压计算
 * ============================================================================ */

float ads1115_raw_to_voltage(int16_t raw)
{
    return (float)raw * ADS1115_FS_VOLTAGE / ADS1115_MAX_CODE;
}

esp_err_t ads1115_read_voltage(uint8_t channel, float *voltage)
{
    int16_t raw;
    esp_err_t ret = ads1115_read_raw(channel, &raw);
    if (ret != ESP_OK) return ret;
    *voltage = ads1115_raw_to_voltage(raw);
    return ESP_OK;
}

/* ============================================================================
 * 滑动平均滤波
 * ============================================================================ */

/**
 * @brief 读取通道电压, 经滑动平均滤波
 *
 * 连续采样 window 次, 去掉最大/最小值后取平均 (中位平均),
 * 有效抑制 50Hz 工频干扰和随机噪声。
 */
static esp_err_t ads1115_read_voltage_filtered(uint8_t channel,
                                                float *voltage, int window)
{
    if (window < 1) window = 1;
    if (window > 20) window = 20;  /* 限制最大窗口, 避免太慢 */

    float sum = 0.0f;
    float v_max = -999.0f;
    float v_min =  999.0f;
    float v;

    for (int i = 0; i < window; i++) {
        esp_err_t ret = ads1115_read_voltage(channel, &v);
        if (ret != ESP_OK) return ret;

        sum += v;
        if (v > v_max) v_max = v;
        if (v < v_min) v_min = v;

        /* 采样间隔 5ms, 让 ADC 电容充分放电 */
        if (i < window - 1) {
            vTaskDelay(pdMS_TO_TICKS(5));
        }
    }

    /* 去掉最大最小值后取平均 (window ≥ 3 时生效) */
    if (window >= 3) {
        sum = sum - v_max - v_min;
        *voltage = sum / (float)(window - 2);
    } else {
        *voltage = sum / (float)window;
    }

    return ESP_OK;
}

/* ============================================================================
 * 电池电压
 * ============================================================================ */

esp_err_t ads1115_read_battery(float *battery_v)
{
    float v_ain1;
    esp_err_t ret = ads1115_read_voltage(ADS1115_CHANNEL_BATTERY, &v_ain1);
    if (ret != ESP_OK) return ret;

    *battery_v = v_ain1 * ADS1115_BATT_DIV_RATIO;
    ESP_LOGI(TAG, "电池: %.2f V (AIN1=%.3fV)", *battery_v, v_ain1);
    return ESP_OK;
}

/* ============================================================================
 * 气压计算
 * ============================================================================ */

esp_err_t ads1115_read_pressure(float *pressure_pa)
{
    float v_ain0;
    esp_err_t ret = ads1115_read_voltage_filtered(ADS1115_CHANNEL_XGZP6847,
                                                   &v_ain0,
                                                   ADS1115_FILTER_WINDOW);
    if (ret != ESP_OK) return ret;

    /* 还原传感器真实电压 (乘分压比, 转 mV) */
    float v_sensor_mv = v_ain0 * ADS1115_PRES_DIV_RATIO * 1000.0f;

    /* map(mV → Pa): 使用运行时校准值 */
    if (v_sensor_mv <= s_cal_v0_mv) {
        *pressure_pa = 0.0f;
    } else if (v_sensor_mv >= s_cal_v40_mv) {
        *pressure_pa = XGZP6847_RANGE_PA;
    } else {
        *pressure_pa = (v_sensor_mv - s_cal_v0_mv)
                     * XGZP6847_RANGE_PA
                     / (s_cal_v40_mv - s_cal_v0_mv);
    }

    ESP_LOGI(TAG, "气压: AIN0=%.3fV → sensor=%.1fmV → %.0f Pa (%.2f kPa) [cal:%.0f/%.0fmV]",
             v_ain0, v_sensor_mv, *pressure_pa, *pressure_pa / 1000.0f,
             s_cal_v0_mv, s_cal_v40_mv);

    return ESP_OK;
}

/* ============================================================================
 * 校准 — 对标 STM32 源码的 Voltage_0 / Voltage_40 校准流程
 * ============================================================================ */

esp_err_t ads1115_calibrate_zero(void)
{
    float v_ain0;
    /* 采集当前传感器电压作为零点 */
    esp_err_t ret = ads1115_read_voltage_filtered(ADS1115_CHANNEL_XGZP6847,
                                                   &v_ain0,
                                                   ADS1115_FILTER_WINDOW);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "零点校准失败: 读取电压出错");
        return ret;
    }

    s_cal_v0_mv = v_ain0 * ADS1115_PRES_DIV_RATIO * 1000.0f;
    ESP_LOGI(TAG, "✓ 零点校准完成: V0 = %.1f mV (AIN0=%.3fV)", s_cal_v0_mv, v_ain0);
    return ESP_OK;
}

esp_err_t ads1115_calibrate_full(void)
{
    float v_ain0;
    /* 采集当前传感器电压作为满量程 (40kPa) */
    esp_err_t ret = ads1115_read_voltage_filtered(ADS1115_CHANNEL_XGZP6847,
                                                   &v_ain0,
                                                   ADS1115_FILTER_WINDOW);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "满量程校准失败: 读取电压出错");
        return ret;
    }

    s_cal_v40_mv = v_ain0 * ADS1115_PRES_DIV_RATIO * 1000.0f;
    ESP_LOGI(TAG, "✓ 满量程校准完成: V40 = %.1f mV (AIN0=%.3fV)", s_cal_v40_mv, v_ain0);
    return ESP_OK;
}

void ads1115_calibrate_reset(void)
{
    s_cal_v0_mv  = XGZP6847_DEFAULT_V0_MV;
    s_cal_v40_mv = XGZP6847_DEFAULT_V40_MV;
    ESP_LOGI(TAG, "校准值已重置: V0=%.0f mV, V40=%.0f mV",
             s_cal_v0_mv, s_cal_v40_mv);
}

void ads1115_calibrate_get(float *v0_mv, float *v40_mv)
{
    if (v0_mv)  *v0_mv  = s_cal_v0_mv;
    if (v40_mv) *v40_mv = s_cal_v40_mv;
}

/* ============================================================================
 * 连续转换模式 — 写一次配置, 之后每次只读值 (≈1ms, 不等 ADC)
 * ============================================================================ */

static const uint16_t s_cont_config_map[4] = {
    ADS1115_CONFIG_CONT_CH0, ADS1115_CONFIG_CONT_CH1, 0, 0,
};

esp_err_t ads1115_start_continuous(uint8_t channel)
{
    if (channel > 1) return ESP_ERR_INVALID_ARG;
    return ads1115_write_config(s_cont_config_map[channel]);
}

esp_err_t ads1115_stop_continuous(uint8_t channel)
{
    /* 写一个单次转换配置即可退出连续模式 */
    if (channel > 3) return ESP_ERR_INVALID_ARG;
    esp_err_t ret = ads1115_write_config(s_config_map[channel]);
    if (ret == ESP_OK) {
        ESP_LOGI(TAG, "连续模式已停止 (ch%d → 单次)", channel);
    }
    return ret;
}

esp_err_t ads1115_read_continuous(int16_t *raw)
{
    return ads1115_read_conversion(raw);
}
