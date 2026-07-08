/*
 * ble_health_client.h — RV1126B BLE 健康监测客户端
 *
 * 功能:
 *   1. 后台自动连接 ESP32 "ESP_SENSOR" BLE 设备, 断开自动重连
 *   2. 封装所有控制指令 (0xBAxx) 为接口函数 (CB 组供手机调试, 主机不用)
 *   3. 接收传感器数据通知, 通过回调输出
 *
 * 依赖:
 *   - BlueZ D-Bus API (libdbus-1)
 *   - C++17 (std::thread, std::function)
 *
 * 用法:
 *   BleHealthClient::instance().start();          // 启动后台线程
 *   BleHealthClient::instance().cmd_start_collect(); // 发送控制指令
 *   BleHealthClient::instance().set_data_callback([](const std::string& s) {
 *       printf("收到: %s\n", s.c_str());
 *   });
 */

#ifndef BLE_HEALTH_CLIENT_H
#define BLE_HEALTH_CLIENT_H

#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include <atomic>
#include <mutex>

/* ============================================================================
 * 命令枚举 — 与 ESP32 端严格一致
 * ============================================================================ */

enum class BleCmd : uint16_t {
    /* ── BA 组: 基础采集 ── */
    START_COLLECT    = 0xBA01,   /* 开始采集 (心率 + 体温) */
    STOP_COLLECT     = 0xBA02,   /* 停止采集 */
    AMBIENT_ONCE     = 0xBA03,   /* 单次环境温度采集 */
    BP_MEASURE       = 0xBA04,   /* 开始血压测量 */
    BATT_VOLTAGE      = 0xBA05,   /* 采集电池电压 */
    STOP_BP_MEASURE   = 0xBA06,   /* 强制停止血压测量 */
};

/* 前向声明 (避免在头文件中暴露 dbus 依赖) */
struct DBusMessage;

/* ============================================================================
 * BLE 连接状态
 * ============================================================================ */

enum class BleState {
    IDLE,           /* 未启动 */
    SCANNING,       /* 正在扫描 ESP_SENSOR */
    CONNECTING,     /* 正在连接 */
    DISCOVERING,    /* 正在发现 GATT 服务 */
    READY,          /* 已就绪, 可收发数据 */
    DISCONNECTED,   /* 连接断开, 等待重连 */
};

/* ============================================================================
 * BleHealthClient — 单例
 * ============================================================================ */

class BleHealthClient {
public:
    using DataCallback   = std::function<void(const std::string& data)>;
    using StateCallback  = std::function<void(BleState state)>;
    using RespCallback   = std::function<void(uint16_t resp_code)>; /* 应答回调 0xAB01/02/04/06 */

    static BleHealthClient& instance();

    /* ── 生命周期 ── */
    void start();                           /* 启动后台 BLE 线程 */
    void stop();                            /* 停止并释放资源 */
    BleState state() const;                 /* 获取当前状态 */

    /* ── 回调设置 ── */
    void set_data_callback(DataCallback cb); /* 收到传感器数据时回调 */
    void set_state_callback(StateCallback cb); /* 连接状态变化时回调 */
    void set_resp_callback(RespCallback cb);  /* 收到命令应答时回调 */

    /* ── 连接状态查询 ── */
    bool is_ready() const;                  /* 是否已就绪可通信 */
    bool is_connected() const;              /* 是否已连接 (含 discover) */

    /* ── BA 组: 基础采集指令 ── */
    void cmd_start_collect();               /* 0xBA01 */
    void cmd_stop_collect();                /* 0xBA02 */
    void cmd_ambient_once();                /* 0xBA03 */
    void cmd_bp_measure();                  /* 0xBA04 */
    void cmd_batt_voltage();                /* 0xBA05 */
    void cmd_stop_bp_measure();             /* 0xBA06 */

    /* ── 通用命令发送 (供扩展) ── */
    bool send_command(uint16_t cmd, const uint8_t* data = nullptr, size_t len = 0);

private:
    BleHealthClient();
    ~BleHealthClient();
    BleHealthClient(const BleHealthClient&) = delete;
    BleHealthClient& operator=(const BleHealthClient&) = delete;

    void run();                             /* 主循环 (运行在独立线程) */
    void send_cmd_internal(uint16_t cmd, const uint8_t* extra = nullptr, size_t extra_len = 0);
    void change_state(BleState s);          /* 状态切换 + 回调通知 */
    void on_properties_changed(DBusMessage* signal); /* 处理属性变化信号 */
    void flush_pending_commands();          /* 发送积压命令 */

    /* ── 状态变量 ── */
    std::atomic<BleState> state_{BleState::IDLE};
    std::atomic<bool> running_{false};
    std::atomic<bool> ready_{false};

    /* ── 回调 ── */
    mutable std::mutex cb_mutex_;
    DataCallback data_cb_;
    StateCallback state_cb_;
    RespCallback  resp_cb_;

    /* ── D-Bus 内部 (PIMPL 隐藏实现细节) ── */
    struct Impl;
    Impl* impl_;

    /* ── 命令队列 ── */
    std::mutex cmd_mutex_;
    struct PendingCmd {
        uint16_t cmd;
        std::vector<uint8_t> extra;
    };
    std::vector<PendingCmd> pending_cmds_;
};

#endif /* BLE_HEALTH_CLIENT_H */
