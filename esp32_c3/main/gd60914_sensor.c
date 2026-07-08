/*
 * gd60914_sensor.c — GD60914 红外温度传感器 驱动实现
 *
 * 基于通用 i2c_bus 层, 仅关注传感器协议逻辑。
 *
 * 测量流程 (以手腕体温为例):
 *   1. 读 0x81 → 设置手腕模式 (应答 0x8181)
 *   2. 读 0x1A → 触发测量     (应答 0x55AA)
 *   3. 等待 500ms
 *   4. 读 0x1C → 获取有符号温度值 → ÷10 = 摄氏度
 */

#include "gd60914_sensor.h"
#include "i2c_bus.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "GD60914";

/* ── GD60914 设备句柄 ── */
static i2c_master_dev_handle_t s_dev_handle = NULL;

/* ============================================================================
 * 初始化
 * ============================================================================ */

esp_err_t gd60914_sensor_init(void)
{
    esp_err_t ret = i2c_bus_add_device(GD60914_I2C_ADDR_7BIT, &s_dev_handle);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "GD60914 设备注册失败");
        return ret;
    }
    ESP_LOGI(TAG, "GD60914 传感器初始化完成");
    return ESP_OK;
}

/* ============================================================================
 * 温度换算: 原始 uint16_t → float 摄氏度
 * ============================================================================ */

float gd60914_raw_to_celsius(uint16_t raw)
{
    int16_t signed_val = (int16_t)raw;
    return (float)signed_val / 10.0f;
}

/* ============================================================================
 * 内部: 体温模式 (额头/手腕) 测量序列
 * ============================================================================ */

static esp_err_t measure_body_temp(uint8_t mode_reg, uint16_t expected_ack,
                                   float *temperature_c)
{
    esp_err_t ret;
    uint16_t resp;

    /* 1. 选择测量模式 */
    ret = i2c_bus_read_reg16(s_dev_handle, mode_reg, &resp);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "模式选择失败 (reg=0x%02X)", mode_reg);
        return ret;
    }
    // ESP_LOGD(TAG, "模式已设置 (reg=0x%02X, ack=0x%04X)", mode_reg, resp);

    /* 2. 触发体温测量 */
    ret = i2c_bus_read_reg16(s_dev_handle, GD60914_REG_BODY_TEMP_TRIG, &resp);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "触发测量失败");
        return ret;
    }
    if (resp != GD60914_RESP_TRIG_ACK)
    {
        ESP_LOGW(TAG, "触发应答异常: 期望 0x%04X, 实际 0x%04X",
                 GD60914_RESP_TRIG_ACK, resp);
    }

    /* 3. 等待 500ms */
    vTaskDelay(pdMS_TO_TICKS(GD60914_DELAY_MEASURE_MS));

    /* 4. 读取温度数据 */
    ret = i2c_bus_read_reg16(s_dev_handle, GD60914_REG_TEMP_DATA, &resp);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "读取温度数据失败");
        return ret;
    }

    *temperature_c = gd60914_raw_to_celsius(resp);
    // ESP_LOGI(TAG, "体温测量: raw=0x%04X → %.1f℃", resp, *temperature_c);
    return ESP_OK;
}

/* ============================================================================
 * 内部: 非体温模式 (物体/环境) 测量序列
 * ============================================================================ */

static esp_err_t measure_non_body_temp(uint8_t trigger_reg, float *temperature_c)
{
    esp_err_t ret;
    uint16_t resp;

    /* 1. 触发测量 */
    ret = i2c_bus_read_reg16(s_dev_handle, trigger_reg, &resp);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "触发测量失败 (reg=0x%02X)", trigger_reg);
        return ret;
    }
    ESP_LOGD(TAG, "触发应答: 0x%04X", resp);

    /* 2. 等待 500ms */
    vTaskDelay(pdMS_TO_TICKS(GD60914_DELAY_MEASURE_MS));

    /* 3. 读取温度数据 */
    ret = i2c_bus_read_reg16(s_dev_handle, GD60914_REG_TEMP_DATA, &resp);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "读取温度数据失败");
        return ret;
    }

    *temperature_c = gd60914_raw_to_celsius(resp);
    ESP_LOGI(TAG, "温度测量: raw=0x%04X → %.1f℃", resp, *temperature_c);
    return ESP_OK;
}

/* ============================================================================
 * 快速连续采集 — 设一次模式, 连续触发, 用于滤波
 * ============================================================================ */

int gd60914_measure_burst(gd60914_mode_t mode, int count, float *out)
{
    if (s_dev_handle == NULL || out == NULL || count < 1) return 0;
    if (count > 10) count = 10;

    uint8_t  mode_reg, trigger_reg;
    bool     is_body;

    switch (mode) {
    case GD60914_MODE_WRIST:
        mode_reg = GD60914_REG_WRIST_MODE;
        trigger_reg = GD60914_REG_BODY_TEMP_TRIG;
        is_body = true;
        break;
    case GD60914_MODE_FOREHEAD:
        mode_reg = GD60914_REG_FOREHEAD_MODE;
        trigger_reg = GD60914_REG_BODY_TEMP_TRIG;
        is_body = true;
        break;
    case GD60914_MODE_OBJECT:
        trigger_reg = GD60914_REG_OBJECT_TRIG;
        is_body = false;
        break;
    case GD60914_MODE_AMBIENT:
        trigger_reg = GD60914_REG_AMBIENT_TRIG;
        is_body = false;
        break;
    default: return 0;
    }

    /* ── 步骤 1: 设置模式 (只设一次) ── */
    if (is_body) {
        uint16_t resp;
        esp_err_t ret = i2c_bus_read_reg16(s_dev_handle, mode_reg, &resp);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "burst 模式设置失败");
            return 0;
        }
        ESP_LOGD(TAG, "burst 模式已设置 (0x%02X → 0x%04X)", mode_reg, resp);
    }

    /* ── 步骤 2: 连续触发 → 等待 → 读取 ── */
    int success = 0;
    for (int i = 0; i < count; i++) {
        uint16_t resp;

        /* 触发测量 */
        if (i2c_bus_read_reg16(s_dev_handle, trigger_reg, &resp) != ESP_OK) {
            ESP_LOGW(TAG, "burst[%d] 触发失败", i);
            continue;
        }

        /* 等 500ms */
        vTaskDelay(pdMS_TO_TICKS(GD60914_DELAY_MEASURE_MS));

        /* 读温度 */
        if (i2c_bus_read_reg16(s_dev_handle, GD60914_REG_TEMP_DATA, &resp) != ESP_OK) {
            ESP_LOGW(TAG, "burst[%d] 读温度失败", i);
            continue;
        }

        out[success] = gd60914_raw_to_celsius(resp);
        ESP_LOGD(TAG, "burst[%d]: raw=0x%04X → %.1f℃", i, resp, out[success]);
        success++;
    }

    ESP_LOGI(TAG, "burst 完成: %d/%d 次成功", success, count);
    return success;
}

/* ============================================================================
 * 公共接口: 统一测量入口
 * ============================================================================ */

esp_err_t gd60914_measure(gd60914_mode_t mode, float *temperature_c)
{
    if (s_dev_handle == NULL)
    {
        ESP_LOGE(TAG, "传感器未初始化");
        return ESP_ERR_INVALID_STATE;
    }
    if (temperature_c == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    switch (mode)
    {
    case GD60914_MODE_WRIST:
        // ESP_LOGI(TAG, "=== 手腕体温测量 ===");
        return measure_body_temp(GD60914_REG_WRIST_MODE,
                                 GD60914_RESP_MODE_WRIST, temperature_c);
    case GD60914_MODE_FOREHEAD:
        // ESP_LOGI(TAG, "=== 额头体温测量 ===");
        return measure_body_temp(GD60914_REG_FOREHEAD_MODE,
                                 GD60914_RESP_MODE_ACK, temperature_c);
    case GD60914_MODE_OBJECT:
        // ESP_LOGI(TAG, "=== 物体温度测量 ===");
        return measure_non_body_temp(GD60914_REG_OBJECT_TRIG, temperature_c);
    case GD60914_MODE_AMBIENT:
        // ESP_LOGI(TAG, "=== 环境温度测量 ===");
        return measure_non_body_temp(GD60914_REG_AMBIENT_TRIG, temperature_c);
    default:
        ESP_LOGE(TAG, "无效的测量模式: %d", mode);
        return ESP_ERR_INVALID_ARG;
    }
}
