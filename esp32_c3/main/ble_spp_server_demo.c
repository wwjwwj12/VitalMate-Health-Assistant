/*
 * SPDX-FileCopyrightText: 2021-2026 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Unlicense OR CC0-1.0
 *
 * ============================================================================
 * 精简版 BLE SPP Server — 传感器数据采集 + 蓝牙通知 + 主机命令接收
 * ============================================================================
 *
 * 整体数据流:
 *
 *   传感器(I2C/UART/GPIO) ──读取──> 传感器任务 ──notify──> BLE 客户端(主机)
 *   BLE 客户端(主机)      ──write──> 命令特征值  ──回调──> 直接解析执行
 *
 * GATT 服务 (UUID 0xABF0):
 *   ├── 数据通知特征值 (0xABF2): Notify + Read   → 向主机推送传感器数据
 *   └── 命令接收特征值 (0xABF3): Write  + Read   → 接收主机下发的指令
 *
 * 与官方 demo 相比，精简/删除了:
 *   - Data Receive 特征值(双向透传 → 不需要)
 *   - Status Notify 特征值(用不到)
 *   - 心跳保活机制(需要可自行加回)
 *   - Prepare Write 链表缓冲(主机不会发大数据)
 *   - 自定义 ## 分包协议(单次 sensor 数据不超 MTU)
 *   - 命令队列(spp_cmd_task) → 直接在回调里处理命令
 *   - UART 透传任务        → 改成传感器采集任务
 */

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_bt.h"
#include "string.h"

#include "esp_gap_ble_api.h"
#include "esp_gatts_api.h"
#include "esp_bt_defs.h"
#include "esp_bt_main.h"
#include "ble_spp_server_demo.h"
#include "esp_gatt_common_api.h"
#include "i2c_bus.h"
#include "gd60914_sensor.h"
#include "mks142_sensor.h"
#include "ads1115.h"
#include "blood_pressure.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"

/* ============================================================================
 * 硬件引脚
 * ============================================================================ */
#define SWITCH_GPIO             2       /* 接触开关: 高电平=手臂靠近 */

/* ============================================================================
 * 日志标签 & 宏定义
 * ============================================================================ */

#define GATTS_TABLE_TAG "SENSOR_SPP"
#define SPP_PROFILE_NUM 1
#define SPP_PROFILE_APP_IDX 0
#define ESP_SPP_APP_ID 0x56
#define SAMPLE_DEVICE_NAME "ESP_SENSOR" /* GAP 层广播的设备名 */
#define SPP_SVC_INST_ID 0
#define SPP_GATT_MTU_SIZE (512)

/* ============================================================================
 * 自定义 SPP 服务 UUID 和 特征值 UUID
 * ============================================================================ */

/* SPP 主服务 UUID: 0xABF0 */
static const uint16_t spp_service_uuid = 0xABF0;

/* 特征值 UUID */
#define ESP_GATT_UUID_SPP_DATA_NOTIFY 0xABF2     /* 传感器数据通知(主机读+订阅通知) */
#define ESP_GATT_UUID_SPP_COMMAND_RECEIVE 0xABF3 /* 主机命令下发(主机写) */

/* ============================================================================
 * 广播数据 — BLE 客户端扫描时看到的内容
 * ============================================================================ */

static const uint8_t spp_adv_data[23] = {
    /* Flags: LE General Discoverable + BR/EDR Not Supported */
    0x02, ESP_BLE_AD_TYPE_FLAG, 0x06,
    /* 16-bit Service UUID 完整列表: 0xABF0 */
    0x03, ESP_BLE_AD_TYPE_16SRV_CMPL, 0xF0, 0xAB,
    /* 完整设备名: "ESP_SENSOR" (10 字节) */
    0x0B, ESP_BLE_AD_TYPE_NAME_CMPL,
    'E', 'S', 'P', '_', 'S', 'E', 'N', 'S', 'O', 'R'};

/* ============================================================================
 * 广播参数
 * ============================================================================ */

static esp_ble_adv_params_t spp_adv_params = {
    .adv_int_min = ESP_BLE_GAP_ADV_ITVL_MS(20), /* 最小广播间隔 20ms */
    .adv_int_max = ESP_BLE_GAP_ADV_ITVL_MS(40), /* 最大广播间隔 40ms */
    .adv_type = ADV_TYPE_IND,                   /* 可连接、可扫描的间接广播 */
    .own_addr_type = BLE_ADDR_TYPE_PUBLIC,
    .channel_map = ADV_CHNL_ALL, /* 37/38/39 三个广播信道 */
    .adv_filter_policy = ADV_FILTER_ALLOW_SCAN_ANY_CON_ANY,
};

/* ============================================================================
 * 全局状态变量
 * ============================================================================ */

static uint16_t spp_mtu_size = SPP_GATT_MTU_SIZE; /* 当前协商的 MTU */
static uint16_t spp_conn_id = 0xffff;             /* 当前连接 ID, 0xffff 表示未连接 */
static esp_gatt_if_t spp_gatts_if = 0xff;         /* 当前 GATT 接口 */
static bool enable_data_ntf = false;              /* 主机是否已订阅数据通知 */
static bool is_connected = false;                 /* 是否已建立 BLE 连接 */
static esp_bd_addr_t spp_remote_bda = {
    0x0,
}; /* 远端设备地址 */

/* GATT 属性句柄表 — 创建属性表后由协议栈填充 */
static uint16_t spp_handle_table[SPP_IDX_NB];

/* 传感器数据通知开关句柄 — 方便外部任务判断是否能发送 */
uint16_t spp_data_notify_handle = 0;

/* ============================================================================
 * GATT 属性表 — 定义服务的 "骨架"
 * ============================================================================ */

#define CHAR_DECLARATION_SIZE (sizeof(uint8_t))

static const uint16_t primary_service_uuid = ESP_GATT_UUID_PRI_SERVICE;
static const uint16_t character_declaration_uuid = ESP_GATT_UUID_CHAR_DECLARE;
static const uint16_t character_client_config_uuid = ESP_GATT_UUID_CHAR_CLIENT_CONFIG;

/* 各特征值的属性 */
static const uint8_t char_prop_read_notify = ESP_GATT_CHAR_PROP_BIT_READ | ESP_GATT_CHAR_PROP_BIT_NOTIFY;
static const uint8_t char_prop_read_write = ESP_GATT_CHAR_PROP_BIT_WRITE_NR | ESP_GATT_CHAR_PROP_BIT_READ;

/* --- 数据通知特征值: 默认值 & CCCD 初始值 --- */
static const uint16_t spp_data_notify_uuid = ESP_GATT_UUID_SPP_DATA_NOTIFY;
static const uint8_t spp_data_notify_val[20] = {0x00};
static const uint8_t spp_data_notify_ccc[2] = {0x00, 0x00}; /* 初始关闭通知 */

/* --- 命令接收特征值: 默认值 --- */
static const uint16_t spp_command_uuid = ESP_GATT_UUID_SPP_COMMAND_RECEIVE;
static const uint8_t spp_command_val[10] = {0x00};

/*
 * GATT 属性数据库 — 协议栈根据此表创建服务的所有属性和句柄
 *
 *   索引                          | 内容
 *   SPP_IDX_SVC                   | 主服务声明 (UUID=0xABF0)
 *   SPP_IDX_SPP_DATA_NOTIFY_CHAR  | 数据通知特征值声明
 *   SPP_IDX_SPP_DATA_NTY_VAL      | 数据通知特征值 — 值
 *   SPP_IDX_SPP_DATA_NTF_CFG      | 数据通知特征值 — CCCD (客户端配置描述符)
 *   SPP_IDX_SPP_COMMAND_CHAR      | 命令接收特征值声明
 *   SPP_IDX_SPP_COMMAND_VAL       | 命令接收特征值 — 值
 */
static const esp_gatts_attr_db_t spp_gatt_db[SPP_IDX_NB] = {

    /* ── 主服务声明 ── */
    [SPP_IDX_SVC] = {
        {ESP_GATT_AUTO_RSP},
        {ESP_UUID_LEN_16, (uint8_t *)&primary_service_uuid, ESP_GATT_PERM_READ,
         sizeof(spp_service_uuid), sizeof(spp_service_uuid), (uint8_t *)&spp_service_uuid}},

    /* ── 数据通知特征值: 声明 ── */
    [SPP_IDX_SPP_DATA_NOTIFY_CHAR] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid, ESP_GATT_PERM_READ, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE, (uint8_t *)&char_prop_read_notify}},

    /* ── 数据通知特征值: 值 ── */
    [SPP_IDX_SPP_DATA_NTY_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&spp_data_notify_uuid, ESP_GATT_PERM_READ, SPP_DATA_MAX_LEN, sizeof(spp_data_notify_val), (uint8_t *)spp_data_notify_val}},

    /* ── 数据通知特征值: CCCD (主机读写此描述符来订阅/取消通知) ── */
    [SPP_IDX_SPP_DATA_NTF_CFG] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&character_client_config_uuid, ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, sizeof(uint16_t), sizeof(spp_data_notify_ccc), (uint8_t *)spp_data_notify_ccc}},

    /* ── 命令接收特征值: 声明 ── */
    [SPP_IDX_SPP_COMMAND_CHAR] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&character_declaration_uuid, ESP_GATT_PERM_READ, CHAR_DECLARATION_SIZE, CHAR_DECLARATION_SIZE, (uint8_t *)&char_prop_read_write}},

    /* ── 命令接收特征值: 值 ── */
    [SPP_IDX_SPP_COMMAND_VAL] = {{ESP_GATT_AUTO_RSP}, {ESP_UUID_LEN_16, (uint8_t *)&spp_command_uuid, ESP_GATT_PERM_READ | ESP_GATT_PERM_WRITE, SPP_CMD_MAX_LEN, sizeof(spp_command_val), (uint8_t *)spp_command_val}},
};

/* ============================================================================
 * 辅助函数: 根据句柄查找 GATT 属性表索引
 * ============================================================================ */

static uint8_t find_char_index(uint16_t handle)
{
    for (int i = 0; i < SPP_IDX_NB; i++)
    {
        if (handle == spp_handle_table[i])
        {
            return i;
        }
    }
    return 0xff; /* 未找到 */
}

/* ============================================================================
 * 命令处理函数 — 主机下发命令时调用
 * ============================================================================
 *
 * 在这里根据主机的命令内容做相应处理:
 *   - 修改采样频率
 *   - 切换传感器通道
 *   - 校准/复位传感器
 *   - 等等...
 *
 * 当前为模板: 仅打印日志
 */
/* 采集开关 — 主机通过 BLE 0xABF3 下发 2 字节命令 */
static volatile bool s_collecting    = false;
static volatile bool s_ambient_once  = false;  /* BA03: 单次环境温度 */
static volatile bool s_bp_requested  = false;  /* BA04: 血压测量 */
static volatile bool s_batt_requested = false; /* BA05: 电池电压 */
static volatile bool s_pressure_once = false;  /* CB03: 单次气压读取 */
static volatile bool s_cal_zero = false;       /* CB04: 气压零点校准 */
static volatile bool s_cal_reset = false;      /* CB05: 恢复默认校准 */
static volatile bool s_pi_report = false;      /* CB15: 回读 PI 参数 */
static volatile bool s_stop_bp = false;        /* BA06: 强制停止血压测量 */
static bool bp_result_sent = false;            /* 防止重复发送血压结果 */
static EventGroupHandle_t s_bp_event_group = NULL; /* 血压完成事件 */

/* 前置声明 */
bool sensor_data_notify(uint8_t *data, uint16_t len);

static void handle_command(uint8_t *cmd_data, uint16_t cmd_len)
{
    if (cmd_len < 2) return;

    uint16_t cmd = ((uint16_t)cmd_data[0] << 8) | cmd_data[1];
    ESP_LOGI(GATTS_TABLE_TAG, "收到命令: 0x%04X", cmd);

    switch (cmd) {
    case 0xBA01:
        s_collecting = true;
        sensor_data_notify((uint8_t *)"\xAB\x01", 2);
        ESP_LOGI(GATTS_TABLE_TAG, "→ 开始采集 (心率 + 体温) → ACK:AB01");
        break;
    case 0xBA02:
        s_collecting = false;
        sensor_data_notify((uint8_t *)"\xAB\x02", 2);
        ESP_LOGI(GATTS_TABLE_TAG, "→ 停止采集 → ACK:AB02");
        break;
    case 0xBA03:
        s_ambient_once = true;
        ESP_LOGI(GATTS_TABLE_TAG, "→ 单次环境温度采集");
        break;
    case 0xBA04:
        s_bp_requested = true;
        sensor_data_notify((uint8_t *)"\xAB\x04", 2);
        ESP_LOGI(GATTS_TABLE_TAG, "→ 开始血压测量 → ACK:AB04");
        break;
    case 0xBA05:
        s_batt_requested = true;
        ESP_LOGI(GATTS_TABLE_TAG, "→ 采集电池电压");
        break;
    case 0xBA06:
        s_stop_bp = true;
        sensor_data_notify((uint8_t *)"\xAB\x06", 2);
        ESP_LOGI(GATTS_TABLE_TAG, "→ 强制停止血压测量 → ACK:AB06");
        break;

    /* ── 血压计基础测试: 泵/阀 PWM + 气压读取 ── */
    case 0xCB01:
        if (cmd_len >= 3) {
            bp_pump_set((float)cmd_data[2]);  /* 第 3 字节 = 占空比 0~100 */
            ESP_LOGI(GATTS_TABLE_TAG, "→ 气泵 PWM = %d%%", cmd_data[2]);
        }
        break;
    case 0xCB02:
        if (cmd_len >= 3) {
            bp_valve_set((float)cmd_data[2]);  /* 第 3 字节 = 占空比 0~100 */
            ESP_LOGI(GATTS_TABLE_TAG, "→ 电磁阀 PWM = %d%%", cmd_data[2]);
        }
        break;
    case 0xCB03:
        s_pressure_once = true;
        ESP_LOGI(GATTS_TABLE_TAG, "→ 读取气压值");
        break;
    case 0xCB04:
        s_cal_zero = true;
        ESP_LOGI(GATTS_TABLE_TAG, "→ 气压零点校准 (袖带需完全放气)");
        break;
    case 0xCB05:
        s_cal_reset = true;
        ESP_LOGI(GATTS_TABLE_TAG, "→ 恢复默认校准值");
        break;

    /* ── PI 参数动态调节 ── */
    case 0xCB10:  /* Kp: cmd_data[2]/10 */
        if (cmd_len >= 3) { bp_pi_set_kp((float)cmd_data[2] / 10.0f);
            ESP_LOGI(GATTS_TABLE_TAG, "→ PI Kp=%.1f", bp_pi_get_kp()); }
        break;
    case 0xCB11:  /* Ki: cmd_data[2]/10 */
        if (cmd_len >= 3) { bp_pi_set_ki((float)cmd_data[2] / 10.0f);
            ESP_LOGI(GATTS_TABLE_TAG, "→ PI Ki=%.1f", bp_pi_get_ki()); }
        break;
    case 0xCB12:  /* 阀起始占空比 */
        if (cmd_len >= 3) { bp_pi_set_duty_start((float)cmd_data[2]);
            ESP_LOGI(GATTS_TABLE_TAG, "→ 阀起始=%d%%", cmd_data[2]); }
        break;
    case 0xCB13:  /* 阀最小占空比 */
        if (cmd_len >= 3) { bp_pi_set_duty_min((float)cmd_data[2]);
            ESP_LOGI(GATTS_TABLE_TAG, "→ 阀最小=%d%%", cmd_data[2]); }
        break;
    case 0xCB14:  /* 阀最大占空比 */
        if (cmd_len >= 3) { bp_pi_set_duty_max((float)cmd_data[2]);
            ESP_LOGI(GATTS_TABLE_TAG, "→ 阀最大=%d%%", cmd_data[2]); }
        break;
    case 0xCB15:  /* 回读 PI 参数 */
        s_pi_report = true;
        ESP_LOGI(GATTS_TABLE_TAG, "→ 回读 PI 参数");
        break;

    default:
        ESP_LOGW(GATTS_TABLE_TAG, "→ 未知命令: 0x%04X", cmd);
        break;
    }
}

/* ============================================================================
 * 传感器数据发送函数 — 供传感器任务调用
 * ============================================================================
 *
 * 调用 esp_ble_gatts_send_indicate() 将数据通过 BLE 通知主机。
 * 前提: 主机已订阅通知 (enable_data_ntf == true)。
 *
 * 返回: true = 发送成功, false = 发送失败
 */
bool sensor_data_notify(uint8_t *data, uint16_t len)
{
    if (!is_connected)
    {
        ESP_LOGW(GATTS_TABLE_TAG, "未连接, 无法发送数据");
        return false;
    }
    if (!enable_data_ntf)
    {
        ESP_LOGW(GATTS_TABLE_TAG, "主机未订阅通知, 无法发送数据");
        return false;
    }
    if (len > (spp_mtu_size - 3))
    {
        ESP_LOGW(GATTS_TABLE_TAG, "数据过长 %d > MTU-3 (%d), 请分包发送", len, spp_mtu_size - 3);
    }

    /* need_confirm=false → Notify (无需主机确认, 无 status=132 错误) */
    esp_err_t ret = esp_ble_gatts_send_indicate(
        spp_gatts_if,
        spp_conn_id,
        spp_handle_table[SPP_IDX_SPP_DATA_NTY_VAL],
        len,
        data,
        false /* need_confirm: false=Notify, true=Indicate */
    );

    if (ret != ESP_OK)
    {
        ESP_LOGE(GATTS_TABLE_TAG, "发送通知失败: %s", esp_err_to_name(ret));
        return false;
    }
    return true;
}

/* ============================================================================
 * 传感器采集任务 — GD60914 红外温度传感器
 * ============================================================================
 *
 * 手腕体温模式, 每 5 秒采样一次, 将温度通过 BLE 通知发送给主机。
 *
 * 数据格式 (文本, 方便主机解析):
 *   "TEMP:36.5"  — 摄氏温度
 *   "ERR:xxx"    — 传感器读取失败
 */
void sensor_task(void *pvParameters)
{
    float temperature = 0.0f;

    /* 给传感器和 BLE 协议栈留出初始化时间 */
    vTaskDelay(3000 / portTICK_PERIOD_MS);
    ESP_LOGI(GATTS_TABLE_TAG, "传感器任务启动, 模式: 手腕体温");

    for (;;)
    {
        /* ─── 等待 BLE 连接 & 主机订阅通知 ─── */
        if (is_connected && enable_data_ntf)
        {
            /* ─── 执行手腕体温测量 ─── */
            esp_err_t ret = gd60914_measure(GD60914_MODE_WRIST, &temperature);

            if (ret == ESP_OK)
            {
                /* 打包为文本格式: "TEMP:36.5" */
                uint8_t sensor_data[20];
                int len = snprintf((char *)sensor_data, sizeof(sensor_data),
                                   "TEMP:%.1f", temperature);

                sensor_data_notify(sensor_data, len);
                ESP_LOGI(GATTS_TABLE_TAG, "发送温度: %.1f℃", temperature);
            }
            else
            {
                /* 发送错误提示 */
                uint8_t err_msg[] = "ERR:SENSOR";
                sensor_data_notify(err_msg, sizeof(err_msg) - 1);
                ESP_LOGW(GATTS_TABLE_TAG, "传感器读取失败: %s", esp_err_to_name(ret));
            }
        }

        /* 采样间隔: 5 秒 (温度传感器不需要太频繁) */
        vTaskDelay(5000 / portTICK_PERIOD_MS);
    }
    vTaskDelete(NULL);
}

/* ============================================================================
 * GAP 事件处理器 — 处理广播和连接参数更新
 * ============================================================================ */

static void gap_event_handler(esp_gap_ble_cb_event_t event,
                              esp_ble_gap_cb_param_t *param)
{
    switch (event)
    {
    case ESP_GAP_BLE_ADV_DATA_RAW_SET_COMPLETE_EVT:
        /* 广播数据设置完成 → 开始广播 */
        esp_ble_gap_start_advertising(&spp_adv_params);
        break;

    case ESP_GAP_BLE_ADV_START_COMPLETE_EVT:
        if (param->adv_start_cmpl.status != ESP_BT_STATUS_SUCCESS)
        {
            ESP_LOGE(GATTS_TABLE_TAG, "广播启动失败, status %d",
                     param->adv_start_cmpl.status);
            break;
        }
        ESP_LOGI(GATTS_TABLE_TAG, "广播启动成功");
        break;

    case ESP_GAP_BLE_UPDATE_CONN_PARAMS_EVT:
        ESP_LOGI(GATTS_TABLE_TAG,
                 "连接参数更新: status=%d, interval=%d, latency=%d, timeout=%d",
                 param->update_conn_params.status,
                 param->update_conn_params.conn_int,
                 param->update_conn_params.latency,
                 param->update_conn_params.timeout);
        break;

    default:
        break;
    }
}

/* ============================================================================
 * GATT Profile 事件处理器 — 核心: 处理连接/断连/读写/MTU 等事件
 * ============================================================================ */

static void gatts_profile_event_handler(esp_gatts_cb_event_t event,
                                        esp_gatt_if_t gatts_if,
                                        esp_ble_gatts_cb_param_t *param)
{
    esp_ble_gatts_cb_param_t *p_data = (esp_ble_gatts_cb_param_t *)param;
    uint8_t idx = 0xff;

    switch (event)
    {

    /* ── 应用注册成功 ── */
    case ESP_GATTS_REG_EVT:
        ESP_LOGI(GATTS_TABLE_TAG, "GATT 注册成功, app_id=%d", param->reg.app_id);
        /* 设置设备名 → 配置广播数据 → 创建 GATT 属性表 */
        esp_ble_gap_set_device_name(SAMPLE_DEVICE_NAME);
        esp_ble_gap_config_adv_data_raw((uint8_t *)spp_adv_data, sizeof(spp_adv_data));
        esp_ble_gatts_create_attr_tab(spp_gatt_db, gatts_if, SPP_IDX_NB, SPP_SVC_INST_ID);
        break;

    /* ── 主机读取特征值 ── */
    case ESP_GATTS_READ_EVT:
        ESP_LOGI(GATTS_TABLE_TAG, "特征值被读取, handle=%d", param->read.handle);
        break;

    /* ── 主机写入特征值 ── */
    case ESP_GATTS_WRITE_EVT:
        idx = find_char_index(p_data->write.handle);

        if (idx == SPP_IDX_SPP_DATA_NTF_CFG)
        {
            /* ─── 主机写 CCCD → 订阅/取消 数据通知 ─── */
            if ((p_data->write.len == 2) && (p_data->write.value[0] == 0x01) && (p_data->write.value[1] == 0x00))
            {
                ESP_LOGI(GATTS_TABLE_TAG, "✓ 主机订阅数据通知");
                enable_data_ntf = true;
            }
            else if ((p_data->write.len == 2) && (p_data->write.value[0] == 0x02) && (p_data->write.value[1] == 0x00))
            {
                ESP_LOGI(GATTS_TABLE_TAG, "✓ 主机订阅数据指示");
                enable_data_ntf = true;
            }
            else if ((p_data->write.len == 2) && (p_data->write.value[0] == 0x00) && (p_data->write.value[1] == 0x00))
            {
                ESP_LOGI(GATTS_TABLE_TAG, "✗ 主机取消数据通知");
                enable_data_ntf = false;
            }
        }
        else if (idx == SPP_IDX_SPP_COMMAND_VAL)
        {
            /* ─── 主机写命令特征值 → 直接处理 ─── */
            handle_command(p_data->write.value, p_data->write.len);
        }
        else
        {
            ESP_LOGW(GATTS_TABLE_TAG, "未处理的写入: handle=%d", p_data->write.handle);
        }
        break;

    /* ── 通知确认 (仅 Indicate 模式, 当前用 Notify 不会触发) ── */
    case ESP_GATTS_CONF_EVT:
        break;

    /* ── MTU 协商完成 ── */
    case ESP_GATTS_MTU_EVT:
        spp_mtu_size = p_data->mtu.mtu;
        ESP_LOGI(GATTS_TABLE_TAG, "MTU 协商完成: %d", spp_mtu_size);
        break;

    /* ── 属性表创建完成 ── */
    case ESP_GATTS_CREAT_ATTR_TAB_EVT:
        if (param->add_attr_tab.status != ESP_GATT_OK)
        {
            ESP_LOGE(GATTS_TABLE_TAG, "属性表创建失败, error=0x%x",
                     param->add_attr_tab.status);
            break;
        }
        /* 保存所有属性句柄 */
        memcpy(spp_handle_table, param->add_attr_tab.handles, sizeof(spp_handle_table));
        spp_data_notify_handle = spp_handle_table[SPP_IDX_SPP_DATA_NTY_VAL];
        ESP_LOGI(GATTS_TABLE_TAG, "属性表创建成功, 句柄数=%d", param->add_attr_tab.num_handle);
        /* 启动 GATT 服务 */
        esp_ble_gatts_start_service(spp_handle_table[SPP_IDX_SVC]);
        break;

    /* ── 服务启动完成 ── */
    case ESP_GATTS_START_EVT:
        ESP_LOGI(GATTS_TABLE_TAG, "GATT 服务启动, handle=%d",
                 param->start.service_handle);
        break;

    /* ── BLE 连接建立 ── */
    case ESP_GATTS_CONNECT_EVT:
        ESP_LOGI(GATTS_TABLE_TAG, "已连接! conn_id=%u, remote=" ESP_BD_ADDR_STR,
                 param->connect.conn_id,
                 ESP_BD_ADDR_HEX(param->connect.remote_bda));
        spp_conn_id = p_data->connect.conn_id;
        spp_gatts_if = gatts_if;
        is_connected = true;
        memcpy(spp_remote_bda, p_data->connect.remote_bda, sizeof(esp_bd_addr_t));
        break;

    /* ── BLE 连接断开 ── */
    case ESP_GATTS_DISCONNECT_EVT:
        ESP_LOGI(GATTS_TABLE_TAG, "已断开! remote=" ESP_BD_ADDR_STR ", reason=0x%02x",
                 ESP_BD_ADDR_HEX(param->disconnect.remote_bda),
                 param->disconnect.reason);
        /* 重置所有连接状态 */
        spp_mtu_size = SPP_GATT_MTU_SIZE;
        is_connected = false;
        enable_data_ntf = false;
        /* 自动重新开始广播, 等待新连接 */
        esp_ble_gap_start_advertising(&spp_adv_params);
        break;

    /* ── BLE 协议栈发送缓冲区状态 ── */
    case ESP_GATTS_CONGEST_EVT:
        ESP_LOGW(GATTS_TABLE_TAG, "BLE 协议栈拥塞! congested=%d", param->congest.congested);
        break;

    /* ── 以下事件当前不需要处理, 保留入口方便调试 ── */
    case ESP_GATTS_EXEC_WRITE_EVT:
    case ESP_GATTS_RESPONSE_EVT:
    case ESP_GATTS_UNREG_EVT:
    case ESP_GATTS_DELETE_EVT:
    case ESP_GATTS_STOP_EVT:
    case ESP_GATTS_OPEN_EVT:
    case ESP_GATTS_CANCEL_OPEN_EVT:
    case ESP_GATTS_CLOSE_EVT:
    case ESP_GATTS_LISTEN_EVT:
        break;

    default:
        break;
    }
}

/* ============================================================================
 * GATT 事件分发器 — 协议栈回调首先到达这里, 再分发给 profile handler
 * ============================================================================ */

static void gatts_event_handler(esp_gatts_cb_event_t event,
                                esp_gatt_if_t gatts_if,
                                esp_ble_gatts_cb_param_t *param)
{
    if (event == ESP_GATTS_REG_EVT)
    {
        if (param->reg.status == ESP_GATT_OK)
        {
            /* 保存 gatts_if, 后续发送通知时需要用到 */
            spp_gatts_if = gatts_if;
        }
        else
        {
            ESP_LOGE(GATTS_TABLE_TAG, "GATT 应用注册失败, status=%d", param->reg.status);
            return;
        }
    }

    /* 调用 profile 事件处理器 */
    gatts_profile_event_handler(event, gatts_if, param);
}

/* ============================================================================
 * app_main — 程序入口
 * ============================================================================ */

/* ============================================================================
 * 参数有效性判断 (MKS142 只用心率/血氧/微循环)
 * ============================================================================ */
static bool is_valid_hr(uint8_t v) { return v >= 30 && v <= 250; }
static bool is_valid_spo2(uint8_t v) { return v >= 50 && v <= 100; }
static bool is_valid_micro(uint8_t v) { return v >= 1 && v <= 250; }
static bool is_valid_body_temp(float v) { return v >= 34.0f && v <= 42.0f; }
static bool is_valid_amb_temp(float v) { return v >= -10.0f && v <= 50.0f; }

/* ============================================================================
 * 体温滤波 — 连续采集 N 次, 去掉最大最小值后取平均
 *
 * @param mode  测量模式 (GD60914_MODE_WRIST / GD60914_MODE_AMBIENT)
 * @param n     采集次数 (建议 5~7)
 * @param out   输出: 滤波后的温度
 * @return      ESP_OK 成功
 * ============================================================================ */
static esp_err_t temp_filtered_read(gd60914_mode_t mode, int n, float *out)
{
    if (n < 3 || n > 10)
        n = 5;

    bool is_body = (mode == GD60914_MODE_WRIST || mode == GD60914_MODE_FOREHEAD);

    /* 快速连续采集 n 次 (设一次模式, 连续触发, 省去每次模式设置开销) */
    float vals[10];
    int n_read = gd60914_measure_burst(mode, n, vals);

    float sum = 0.0f, vmax = -999.0f, vmin = 999.0f;
    int valid = 0;

    for (int i = 0; i < n_read; i++)
    {
        if (is_body && !is_valid_body_temp(vals[i]))
            continue;
        if (!is_body && !is_valid_amb_temp(vals[i]))
            continue;

        sum += vals[i];
        if (vals[i] > vmax)
            vmax = vals[i];
        if (vals[i] < vmin)
            vmin = vals[i];
        valid++;
    }

    if (valid < 3)
    {
        ESP_LOGW(GATTS_TABLE_TAG, "体温滤波失败: 有效样本不足 (%d/%d, 模式=%s)",
                 valid, n, is_body ? "体温" : "环境");
        return ESP_FAIL;
    }

    if (valid >= 3)
    {
        sum -= vmax;
        sum -= vmin;
        *out = sum / (float)(valid - 2);
    }
    else
    {
        *out = sum / (float)valid;
    }

    ESP_LOGI(GATTS_TABLE_TAG, "体温滤波: %.1f℃ (%d样本, min=%.1f max=%.1f)",
             *out, valid, vmin, vmax);
    return ESP_OK;
}

/* ============================================================================
 * 传感器采集任务 — MKS142 心率/血氧/微循环 + GD60914 滤波手腕体温
 *
 * 命令:
 *   BLE 0xABF3 ← 0xBA01: 开启采集
 *   BLE 0xABF3 ← 0xBA02: 停止采集
 *   BLE 0xABF3 ← 0xBA03: 单次环境温度 (滤波) → 发到 0xABF2
 *   BLE 0xABF3 ← 0xBA04: 血压测量 → 发结果到 0xABF2
 *   BLE 0xABF3 ← 0xBA05: 电池电压 10次滤波 → 发百分比到 0xABF2
 * ============================================================================ */

/* ============================================================================
 * 接触开关检测任务 — GPIO2 高电平 2s → SWITCH:1, 低电平 5s → SWITCH:0
 * ============================================================================ */
static void switch_task(void *arg)
{
    /* ── ADC1_CH2 = GPIO2, 衰减 11dB (0~3.3V 满量程) ── */
    adc_oneshot_unit_handle_t adc_handle = NULL;
    adc_oneshot_unit_init_cfg_t adc_cfg = {
        .unit_id = ADC_UNIT_1,
        .clk_src = ADC_DIGI_CLK_SRC_DEFAULT,
    };
    adc_oneshot_new_unit(&adc_cfg, &adc_handle);

    adc_oneshot_chan_cfg_t ch_cfg = {
        .atten = ADC_ATTEN_DB_12,
        .bitwidth = ADC_BITWIDTH_12,
    };
    adc_oneshot_config_channel(adc_handle, ADC_CHANNEL_2, &ch_cfg);

    /*
     * 边沿触发状态机 (传感器特性: 手放上→3.3V, 10s后自动掉回2V):
     *
     *   ARMED ──上升沿(低→高)──→ 立即发 SWITCH:1 → TRIGGERED
     *   TRIGGERED ──下降沿+持续低2s──→ 发 SWITCH:0 → ARMED
     *
     *   双阈值滞回: <2.4V=低, >2.8V=高, 2.4~2.8V=保持
     */
#define SWITCH_LO_MAX  2.4f
#define SWITCH_HI_MIN  2.8f
#define SWITCH_ADC_MAX 4095.0f
#define SWITCH_VREF    3.3f

    typedef enum { S_ARMED, S_TRIGGERED } sw_state_t;
    sw_state_t state = S_ARMED;
    bool  in_high = false;
    int   lo_cnt = 0;          /* 低压持续计数 */
    const int LO_2S = 20;      /* 100ms × 20 = 2s (确认离开) */

    vTaskDelay(500 / portTICK_PERIOD_MS);
    ESP_LOGI(GATTS_TABLE_TAG, "开关就绪: GPIO2/ADC1, 上升沿→SWITCH:1, 下降沿+2s→SWITCH:0");

    for (;;) {
        int raw;
        adc_oneshot_read(adc_handle, ADC_CHANNEL_2, &raw);
        float voltage = (float)raw * SWITCH_VREF / SWITCH_ADC_MAX;

        /* 滞回判断 */
        bool was_high = in_high;
        if (voltage > SWITCH_HI_MIN)
            in_high = true;
        else if (voltage < SWITCH_LO_MAX)
            in_high = false;
        /* 2.4~2.8V: 保持 */

        if (in_high != was_high) {
            ESP_LOGI(GATTS_TABLE_TAG, "开关跳变: %d→%d (%.2fV) state=%d",
                     was_high, in_high, voltage, state);

            if (in_high && state == S_ARMED) {
                /* 上升沿 + 已就绪 → 立刻通知 */
                state = S_TRIGGERED;
                lo_cnt = 0;
                ESP_LOGI(GATTS_TABLE_TAG, "*** 手已放好, 发送 SWITCH:1 ***");
                sensor_data_notify((uint8_t *)"SWITCH:1", 8);
            }
        }

        if (!in_high) {
            lo_cnt++;
            if (state == S_TRIGGERED && lo_cnt == LO_2S) {
                /* 低压持续 2s → 手已离开 */
                state = S_ARMED;
                ESP_LOGI(GATTS_TABLE_TAG, "*** 手已离开, 发送 SWITCH:0 ***");
                sensor_data_notify((uint8_t *)"SWITCH:0", 8);
            }
        } else {
            lo_cnt = 0;
        }

        vTaskDelay(100 / portTICK_PERIOD_MS);
    }

    adc_oneshot_del_unit(adc_handle);
    vTaskDelete(NULL);
}

/* ============================================================================
 * 电池电压 → 百分比 (12V 锂电池, 满电 12.6V, 亏电 9.0V)
 * ============================================================================ */
static int battery_to_percent(float voltage)
{
    const float v_full  = 12.6f;
    const float v_empty = 9.0f;
    if (voltage >= v_full)  return 100;
    if (voltage <= v_empty) return 0;
    return (int)((voltage - v_empty) / (v_full - v_empty) * 100.0f + 0.5f);
}
static void health_task(void *arg)
{
    mks142_packet_t pkt;
    char notify_buf[256];
    bool was_collecting = false;

    /* 体温 5s 周期发送 */
    TickType_t temp_last_send = 0;
    float temp_accum = 0.0f;
    int   temp_count = 0;
    const float TEMP_SEND_INTERVAL_MS = 6000.0f;

    vTaskDelay(2000 / portTICK_PERIOD_MS);
    ESP_LOGI(GATTS_TABLE_TAG, "健康任务就绪, 等待主机命令 (0xBA01/02/03)...");

    for (;;)
    {

        /* ── 0xBA05: 电池电压 10 次滤波 → 百分比 ── */
        if (s_batt_requested)
        {
            float v_sum = 0.0f, v_max = -999.0f, v_min = 999.0f;
            int v_valid = 0;
            for (int i = 0; i < 10; i++) {
                float v;
                if (ads1115_read_battery(&v) != ESP_OK) continue;
                v_sum += v;
                if (v > v_max) v_max = v;
                if (v < v_min) v_min = v;
                v_valid++;
                vTaskDelay(pdMS_TO_TICKS(20));
            }

            if (v_valid >= 3) {
                float v_avg = (v_sum - v_max - v_min) / (float)(v_valid - 2);
                int pct = battery_to_percent(v_avg);
                int len = snprintf(notify_buf, sizeof(notify_buf),
                                   "BATT:%d%%,%.1fV", pct, v_avg);
                if (sensor_data_notify((uint8_t *)notify_buf, len)) {
                    s_batt_requested = false;
                    ESP_LOGI(GATTS_TABLE_TAG, "电池: %.1fV → %d%% (%d样本)", v_avg, pct, v_valid);
                } else {
                    ESP_LOGW(GATTS_TABLE_TAG, "电池数据发送失败, 下次重试");
                }
            } else {
                s_batt_requested = false; /* 读取失败, 不再重试 */
                ESP_LOGW(GATTS_TABLE_TAG, "电池读取失败");
            }
        }

        /* ── 0xCB03: 单次气压读取 → BLE 发送 ── */
        if (s_pressure_once)
        {
            float pa;
            if (ads1115_read_pressure(&pa) == ESP_OK) {
                int len = snprintf(notify_buf, sizeof(notify_buf),
                                   "PRESSURE:%.0fPa,%.2fkPa,%.1fmmHg",
                                   pa, pa / 1000.0f, pa / 1000.0f * 7.5006f);
                if (sensor_data_notify((uint8_t *)notify_buf, len)) {
                    s_pressure_once = false;
                    ESP_LOGI(GATTS_TABLE_TAG, "气压: %.0f Pa (%.1f mmHg)",
                             pa, pa / 1000.0f * 7.5006f);
                } else {
                    ESP_LOGW(GATTS_TABLE_TAG, "气压数据发送失败, 下次重试");
                }
            } else {
                s_pressure_once = false;
                ESP_LOGW(GATTS_TABLE_TAG, "气压读取失败");
            }
        }

        /* ── 0xCB04: 气压零点校准 (袖带完全放气) ── */
        if (s_cal_zero)
        {
            if (ads1115_calibrate_zero() == ESP_OK) {
                float v0, v40;
                ads1115_calibrate_get(&v0, &v40);
                int len = snprintf(notify_buf, sizeof(notify_buf),
                                   "CAL:OK,V0=%.0fmV,V40=%.0fmV", v0, v40);
                if (sensor_data_notify((uint8_t *)notify_buf, len)) {
                    s_cal_zero = false;
                } else {
                    ESP_LOGW(GATTS_TABLE_TAG, "校准结果发送失败, 下次重试");
                }
            } else {
                if (sensor_data_notify((uint8_t *)"CAL:FAIL", 8)) {
                    s_cal_zero = false;
                }
            }
        }

        /* ── 0xCB05: 恢复默认校准 ── */
        if (s_cal_reset)
        {
            ads1115_calibrate_reset();
            float v0, v40;
            ads1115_calibrate_get(&v0, &v40);
            int len = snprintf(notify_buf, sizeof(notify_buf),
                               "CAL:RST,V0=%.0fmV,V40=%.0fmV", v0, v40);
            if (sensor_data_notify((uint8_t *)notify_buf, len)) {
                s_cal_reset = false;
                ESP_LOGI(GATTS_TABLE_TAG, "校准已重置");
            } else {
                ESP_LOGW(GATTS_TABLE_TAG, "校准结果发送失败, 下次重试");
            }
        }

        /* ── 0xCB15: 回读 PI 参数 ── */
        if (s_pi_report)
        {
            int len = snprintf(notify_buf, sizeof(notify_buf),
                               "PI:Kp=%.1f,Ki=%.1f,Duty=%.0f%%",
                               bp_pi_get_kp(), bp_pi_get_ki(), bp_pi_get_duty());
            if (sensor_data_notify((uint8_t *)notify_buf, len)) {
                s_pi_report = false;
                ESP_LOGI(GATTS_TABLE_TAG, "PI: %s", notify_buf);
            } else {
                ESP_LOGW(GATTS_TABLE_TAG, "PI 参数发送失败, 下次重试");
            }
        }

        /* ── 0xBA06: 强制停止血压测量 + 80% 放气 8s ── */
        if (s_stop_bp)
        {
            s_stop_bp = false;
            /* 如果正在测量, 强行停止 + 丢弃数据 */
            if (bp_get_state() != BP_STATE_IDLE) {
                bp_stop();
                ESP_LOGI(GATTS_TABLE_TAG, "血压测量被强制停止, 丢弃数据");
            }
            /* 80% 占空比放气 8 秒 */
            bp_valve_set(80.0f);
            ESP_LOGI(GATTS_TABLE_TAG, "阀 80%%, 放气 8s...");
            vTaskDelay(8000 / portTICK_PERIOD_MS);
            bp_valve_set(0.0f);
            ESP_LOGI(GATTS_TABLE_TAG, "放气完成, 阀关闭");
            /* 清除残留事件位 */
            if (s_bp_event_group)
                xEventGroupClearBits(s_bp_event_group, BP_EVENT_MASK);
            bp_result_sent = true;
        }

        /* ── 0xBA04: 血压测量 ── */
        if (s_bp_requested)
        {
            s_bp_requested = false;
            bp_result_sent = false;
            /* 清除上次残留的事件位, 避免误触发 */
            if (s_bp_event_group)
                xEventGroupClearBits(s_bp_event_group, BP_EVENT_MASK);
            bp_start();
            ESP_LOGI(GATTS_TABLE_TAG, "血压测量已启动...");
        }

        /* ── 血压测量完成检测 (事件驱动: bp_task 主动置位, 不依赖轮询时机) ── */
        if (!bp_result_sent && s_bp_event_group)
        {
            EventBits_t bits = xEventGroupWaitBits(s_bp_event_group,
                                                    BP_EVENT_MASK,
                                                    pdTRUE,  /* 读取后自动清除 */
                                                    pdFALSE, /* 任意一个位即可 (OR) */
                                                    0);      /* 不阻塞, 立即返回 */
            if (bits & BP_EVENT_DONE)
            {
                bp_result_t bp;
                if (bp_get_result(&bp)) {
                    int len = snprintf(notify_buf, sizeof(notify_buf),
                                       "BP:%.0f/%.0f,HR=%.0f", bp.sbp, bp.dbp, bp.heart_rate);
                    if (sensor_data_notify((uint8_t *)notify_buf, len)) {
                        bp_result_sent = true;
                        ESP_LOGI(GATTS_TABLE_TAG, "血压结果: %.0f/%.0f mmHg, HR=%.0f",
                                 bp.sbp, bp.dbp, bp.heart_rate);
                        /* 延时 1s, 避免与体温/MKS142 数据通知冲突 (status=132) */
                        vTaskDelay(1000 / portTICK_PERIOD_MS);
                    } else {
                        ESP_LOGW(GATTS_TABLE_TAG, "血压结果发送失败, 下次循环重试");
                        if (s_bp_event_group)
                            xEventGroupSetBits(s_bp_event_group, BP_EVENT_DONE);
                    }
                } else {
                    bp_result_sent = true;
                }
            }
            else if (bits & BP_EVENT_ERROR)
            {
                bp_result_sent = true; /* 标记已处理, 不再重试 */
                ESP_LOGW(GATTS_TABLE_TAG, "血压测量失败 (阶梯不足或超压)");
            }
        }

        /* ── 0xBA03: 单次环境温度采集 + 滤波 + 发送 ── */
        if (s_ambient_once)
        {
            float temp_amb;
            if (temp_filtered_read(GD60914_MODE_AMBIENT, 5, &temp_amb) == ESP_OK)
            {
                int len = snprintf(notify_buf, sizeof(notify_buf),
                                   "AMBIENT:%.1f", temp_amb);
                if (sensor_data_notify((uint8_t *)notify_buf, len)) {
                    s_ambient_once = false;
                    ESP_LOGI(GATTS_TABLE_TAG, "发送环境温度: %.1f℃", temp_amb);
                } else {
                    ESP_LOGW(GATTS_TABLE_TAG, "环境温度发送失败, 下次重试");
                }
            } else {
                s_ambient_once = false;
                ESP_LOGW(GATTS_TABLE_TAG, "环境温度读取失败");
            }
        }

        /* ── 采集开关状态转换 ── */
        if (s_collecting && !was_collecting)
        {
            /* 0xBA01 刚收到 → 启动 MKS142 */
            mks142_collect_start();
            ESP_LOGI(GATTS_TABLE_TAG, "MKS142 采集已启动 (0x8A 已发送)");
        }
        if (!s_collecting && was_collecting)
        {
            /* 0xBA02 刚收到 → 停止 MKS142 */
            mks142_collect_stop();
            ESP_LOGI(GATTS_TABLE_TAG, "MKS142 采集已停止 (0x88 已发送)");
        }
        was_collecting = s_collecting;

        /* ── 等待 0xBA01 ── */
        if (!s_collecting)
        {
            vTaskDelay(300 / portTICK_PERIOD_MS);
            continue;
        }

        /* ── 读 MKS142 数据包 (2s 超时, 模块 1.28s/包, 留余量) ── */
        static int mks142_timeout_cnt = 0;

        if (mks142_read_packet(&pkt, 2000) != ESP_OK)
        {
            mks142_timeout_cnt++;
            /* 连续 5 次超时 → 模块可能挂了, 重发启动命令 */
            if (mks142_timeout_cnt >= 5) {
                ESP_LOGW(GATTS_TABLE_TAG, "MKS142 连续超时 %d 次, 尝试重启...",
                         mks142_timeout_cnt);
                mks142_collect_start();
                mks142_timeout_cnt = 0;
            }
            goto check_temp;
        }
        mks142_timeout_cnt = 0;  /* 数据正常, 清零 */

        /* ── 构建数据包: HR / SPO2 / MICRO ── */
        {
            int offset = 0;

            if (is_valid_hr(pkt.heart_rate))
                offset += snprintf(notify_buf + offset, sizeof(notify_buf) - offset,
                                   "HR=%u,", pkt.heart_rate);
            if (is_valid_spo2(pkt.blood_oxygen))
                offset += snprintf(notify_buf + offset, sizeof(notify_buf) - offset,
                                   "SPO2=%u,", pkt.blood_oxygen);
            if (is_valid_micro(pkt.microcirculation))
                offset += snprintf(notify_buf + offset, sizeof(notify_buf) - offset,
                                   "MICRO=%u,", pkt.microcirculation);

            if (offset > 0 && notify_buf[offset - 1] == ',')
                notify_buf[--offset] = '\0';

            if (offset > 0)
            {
                if (sensor_data_notify((uint8_t *)notify_buf, offset)) {
                    ESP_LOGI(GATTS_TABLE_TAG, "发送: %s", notify_buf);
                } else {
                    ESP_LOGW(GATTS_TABLE_TAG, "发送失败: %s", notify_buf);
                }
            }
        }

check_temp:
        /* ── 体温: 仅在需要发送时才测温 (避免 2.5s burst 阻塞 MKS142) ── */
        {
            TickType_t now = xTaskGetTickCount();
            float elapsed_ms = (float)(now - temp_last_send)
                             * portTICK_PERIOD_MS;

            if (elapsed_ms >= TEMP_SEND_INTERVAL_MS)
            {
                /* 到时间了 → 测温 + 累积 + 发送 */
                float t;
                if (temp_filtered_read(GD60914_MODE_WRIST, 3, &t) == ESP_OK)
                {
                    /* 手腕表面温度合理范围: 35~38℃ (接触不良会偏低) */
                    if (t >= 35.0f && t <= 38.0f) {
                        temp_accum += t;
                        temp_count++;
                    } else {
                        ESP_LOGW(GATTS_TABLE_TAG, "体温异常(接触不良?): %.1f℃, 丢弃", t);
                    }
                }

                if (temp_count > 0)
                {
                    float avg = temp_accum / (float)temp_count;
                    int len = snprintf(notify_buf, sizeof(notify_buf),
                                       "TEMP:%.1f", avg);
                    sensor_data_notify((uint8_t *)notify_buf, len);
                    ESP_LOGI(GATTS_TABLE_TAG, "发送体温(6s): %.1f℃ (%d次采样)",
                             avg, temp_count);
                } else {
                    ESP_LOGW(GATTS_TABLE_TAG, "体温: 本轮无有效样本, 跳过发送");
                }
                temp_accum = 0.0f;
                temp_count = 0;
                temp_last_send = now;
            }
        }
    }

    vTaskDelete(NULL);
}

/* ============================================================================
 * app_main — BLE + 多传感器
 * ============================================================================ */
void app_main(void)
{
    esp_err_t ret;

    ESP_LOGI(GATTS_TABLE_TAG, "========================================");
    ESP_LOGI(GATTS_TABLE_TAG, "  多参数健康监测系统");
    ESP_LOGI(GATTS_TABLE_TAG, "========================================");

    /* ── 1. NVS ── */
    ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND)
    {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    /* ── 2. I2C 总线 ── */
    ret = i2c_bus_init(I2C_BUS_DEFAULT_PORT, I2C_BUS_DEFAULT_SDA_GPIO,
                       I2C_BUS_DEFAULT_SCL_GPIO, I2C_BUS_DEFAULT_FREQ_HZ);
    if (ret == ESP_OK)
    {
        i2c_bus_scan();

        ret = gd60914_sensor_init();
        if (ret == ESP_OK)
        {
            ESP_LOGI(GATTS_TABLE_TAG, "GD60914 体温传感器就绪");
        }
        else
        {
            ESP_LOGW(GATTS_TABLE_TAG, "GD60914 未连接, 体温不可用");
        }

        /* ADS1115 (电池 + 气压) */
        ret = ads1115_init();
        if (ret == ESP_OK)
        {
            ESP_LOGI(GATTS_TABLE_TAG, "ADS1115 就绪 (电池 + 气压)");
        }
    }

    /* ── 3. MKS142 UART ── */
    ret = mks142_sensor_init();
    if (ret == ESP_OK)
    {
        ESP_LOGI(GATTS_TABLE_TAG, "MKS142 心率模块就绪");
    }

    /* ── 4. BLE 协议栈 ── */
    ESP_ERROR_CHECK(esp_bt_controller_mem_release(ESP_BT_MODE_CLASSIC_BT));

    esp_bt_controller_config_t bt_cfg = BT_CONTROLLER_INIT_CONFIG_DEFAULT();
    ret = esp_bt_controller_init(&bt_cfg);
    if (ret)
    {
        ESP_LOGE(GATTS_TABLE_TAG, "BLE 控制器失败");
        return;
    }

    ret = esp_bt_controller_enable(ESP_BT_MODE_BLE);
    if (ret)
    {
        ESP_LOGE(GATTS_TABLE_TAG, "BLE 使能失败");
        return;
    }

    ret = esp_bluedroid_init();
    if (ret)
    {
        ESP_LOGE(GATTS_TABLE_TAG, "Bluedroid 失败");
        return;
    }
    ret = esp_bluedroid_enable();
    if (ret)
    {
        ESP_LOGE(GATTS_TABLE_TAG, "Bluedroid 使能失败");
        return;
    }

    esp_ble_gatts_register_callback(gatts_event_handler);
    esp_ble_gap_register_callback(gap_event_handler);
    esp_ble_gatts_app_register(ESP_SPP_APP_ID);

    esp_ble_gatt_set_local_mtu(SPP_GATT_MTU_SIZE);

    /* ── 5. 血压计 ── */
    bp_init();
    bp_set_notify_callback(sensor_data_notify);
    s_bp_event_group = xEventGroupCreate();
    if (s_bp_event_group)
        bp_set_event_group(s_bp_event_group);
    ESP_LOGI(GATTS_TABLE_TAG, "血压计就绪 (事件驱动模式)");

    /* ── 6. 接触开关检测 ── */
    xTaskCreate(switch_task, "switch", 2048, NULL, 3, NULL);

    /* ── 7. 健康采集任务 (心率+体温+电池+血压, BLE 控制) ── */
    xTaskCreate(health_task, "health", 8192, NULL, 3, NULL);
}
