/*
 * mks142_sensor.c — MKS142 智能健康监测模块 UART 驱动实现
 */

#include "mks142_sensor.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <string.h>

static const char *TAG = "MKS142";

/*
 * 引脚配置: 见 mks142_sensor.h
 *   MKS142_UART_TX_PIN = ESP32 TX → 模块 RX
 *   MKS142_UART_RX_PIN = ESP32 RX → 模块 TX
 * 如果没数据, 先交换 header 里的 TX/RX 引脚号 (最常见的问题)
 */

/* ============================================================================
 * UART 初始化
 * ============================================================================ */

esp_err_t mks142_sensor_init(void)
{
    uart_config_t uart_cfg = {
        .baud_rate = MKS142_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    esp_err_t ret = uart_driver_install(MKS142_UART_PORT,
                                        MKS142_UART_RX_BUF_SIZE,
                                        MKS142_UART_TX_BUF_SIZE,
                                        0, NULL, 0);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "UART 驱动安装失败: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = uart_param_config(MKS142_UART_PORT, &uart_cfg);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "UART 参数配置失败: %s", esp_err_to_name(ret));
        return ret;
    }

    ret = uart_set_pin(MKS142_UART_PORT,
                       MKS142_UART_TX_PIN,
                       MKS142_UART_RX_PIN,
                       UART_PIN_NO_CHANGE,
                       UART_PIN_NO_CHANGE);
    if (ret != ESP_OK)
    {
        ESP_LOGE(TAG, "UART 引脚设置失败: %s", esp_err_to_name(ret));
        return ret;
    }

    /* 清空缓冲区 — bootloader 在 GPIO21 输出的乱码会被模块收到,
     * 这里清空 ESP32 侧的缓冲, 并等 200ms 让 bootloader 输出彻底结束 */
    uart_flush_input(MKS142_UART_PORT);
    uart_flush(MKS142_UART_PORT);
    vTaskDelay(pdMS_TO_TICKS(200));

    ESP_LOGI(TAG, "MKS142 初始化完成 (UART%d, %d-8-N-1, TX=GPIO%d, RX=GPIO%d)",
             MKS142_UART_PORT, MKS142_UART_BAUD,
             MKS142_UART_TX_PIN, MKS142_UART_RX_PIN);
    return ESP_OK;
}

esp_err_t mks142_sensor_deinit(void)
{
    return uart_driver_delete(MKS142_UART_PORT);
}

/* ============================================================================
 * 指令发送
 * ============================================================================ */

static void mks142_send_byte(uint8_t cmd)
{
    int len = uart_write_bytes(MKS142_UART_PORT, &cmd, 1);
    ESP_LOGI(TAG, "→ 发送: 0x%02X (%d bytes)", cmd, len);
    /* 等数据发完 */
    uart_wait_tx_done(MKS142_UART_PORT, pdMS_TO_TICKS(100));
}

void mks142_collect_start(void) { mks142_send_byte(MKS142_CMD_COLLECT_START); }
void mks142_collect_stop(void) { mks142_send_byte(MKS142_CMD_COLLECT_STOP); }
void mks142_sleep_enter(void) { mks142_send_byte(MKS142_CMD_SLEEP_ON); }
void mks142_sleep_exit(void) { mks142_send_byte(MKS142_CMD_SLEEP_OFF); }

/* ============================================================================
 * 原始数据 dump — 调试用, 显示串口收到的原始字节
 * ============================================================================ */

void mks142_dump_raw(uint32_t duration_ms)
{
    uint8_t buf[256];
    uint32_t start = xTaskGetTickCount();
    uint32_t deadline = start + pdMS_TO_TICKS(duration_ms);
    int total = 0;

    ESP_LOGI(TAG, "━━━ 开始侦听 UART 原始数据 (%lums) ━━━", duration_ms);

    while (xTaskGetTickCount() < deadline)
    {
        int len = uart_read_bytes(MKS142_UART_PORT, buf, sizeof(buf),
                                  pdMS_TO_TICKS(200));
        if (len > 0)
        {
            total += len;
            ESP_LOGI(TAG, "收到 %d bytes:", len);
            ESP_LOG_BUFFER_HEX(TAG, buf, len);
        }
    }

    if (total == 0)
    {
        ESP_LOGW(TAG, "⚠ 侦听期间未收到任何数据!");
        ESP_LOGW(TAG, "  可能原因:");
        ESP_LOGW(TAG, "  1. TX/RX 接反 — 取消 mks142_sensor.c 顶部注释交换 TX/RX");
        ESP_LOGW(TAG, "  2. 模块需要 5V 供电 (不是 3.3V)");
        ESP_LOGW(TAG, "  3. 模块上电后需要等待初始化");
        ESP_LOGW(TAG, "  4. 波特率不是 38400");
    }
    else
    {
        ESP_LOGI(TAG, "━━━ 侦听结束, 共收到 %d bytes ━━━", total);
    }
}

/* ============================================================================
 * 数据包读取
 * ============================================================================ */

esp_err_t mks142_read_packet(mks142_packet_t *packet, uint32_t timeout_ms)
{
    if (packet == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t *raw = (uint8_t *)packet;
    uint8_t byte;
    int len;

    /* 搜索帧头 0xFF */
    TickType_t start = xTaskGetTickCount();
    TickType_t deadline = start + pdMS_TO_TICKS(timeout_ms);

    while (xTaskGetTickCount() < deadline)
    {
        len = uart_read_bytes(MKS142_UART_PORT, &byte, 1, pdMS_TO_TICKS(50));
        if (len == 1)
        {
            if (byte == MKS142_PACKET_HEADER)
            {
                raw[0] = byte;
                break;
            }
            else
            {
                /* 丢弃非帧头字节, 打印以供调试 */
                ESP_LOGD(TAG, "丢弃: 0x%02X", byte);
            }
        }
    }

    if (raw[0] != MKS142_PACKET_HEADER)
    {
        /* 超时前检查是否有任何数据 */
        size_t pending;
        uart_get_buffered_data_len(MKS142_UART_PORT, &pending);
        if (pending > 0)
        {
            ESP_LOGW(TAG, "超时但有 %d bytes 未读 (可能无帧头 0xFF)", pending);
        }
        return ESP_ERR_TIMEOUT;
    }

    /* 读取剩余 87 字节 */
    int remaining = MKS142_PACKET_SIZE - 1;
    int offset = 1;

    while (remaining > 0)
    {
        len = uart_read_bytes(MKS142_UART_PORT, raw + offset, remaining,
                              pdMS_TO_TICKS(1000));
        if (len > 0)
        {
            remaining -= len;
            offset += len;
        }
        else
        {
            ESP_LOGW(TAG, "读包中断: 已读 %d/88, 还需 %d bytes", offset, remaining);
            return ESP_ERR_TIMEOUT;
        }
    }

    /* 原始数据 dump, 用于和电脑端接收对比 */
    // ESP_LOGI(TAG, "收到数据包:");
    // ESP_LOG_BUFFER_HEX(TAG, raw, MKS142_PACKET_SIZE);
    // ESP_LOGI(TAG, "  偏移65(心率)=%u, 偏移66(血氧)=%u, 偏移67(微循环)=%u",
    //          raw[65], raw[66], raw[67]);

    return ESP_OK;
}

/* ============================================================================
 * 数据包打印
 * ============================================================================ */

void mks142_print_packet(const mks142_packet_t *pkt)
{
    ESP_LOGI(TAG, "━━━━━━ 实时健康数据 ━━━━━━");
    ESP_LOGI(TAG, "  心率:    %3u bpm", pkt->heart_rate);
    ESP_LOGI(TAG, "  血氧:    %3u %%", pkt->blood_oxygen);
    ESP_LOGI(TAG, "  微循环:  %3u", pkt->microcirculation);
    ESP_LOGI(TAG, "  疲劳指数: %3u", pkt->fatigue);
    ESP_LOGI(TAG, "  血压:    %3u / %3u mmHg",
             pkt->systolic_bp, pkt->diastolic_bp);
    ESP_LOGI(TAG, "  心输出量: %3u", pkt->cardiac_output);
    ESP_LOGI(TAG, "  外周阻力: %3u", pkt->peripheral_resistance);
    ESP_LOGI(TAG, "  HRV SDNN: %3u ms", pkt->sdn);
    ESP_LOGI(TAG, "  HRV RMSSD:%3u ms", pkt->rmsd);
    ESP_LOGI(TAG, "━━━━━━━━━━━━━━━━━━━━━━━━");
}
