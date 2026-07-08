#ifndef _WARE_RADAR_H_
#define _WARE_RADAR_H_

#include <stdint.h>
#include <deque>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include <functional>
#include <chrono>

// 串口管理类（需要根据你的实际路径调整）
#include "../uart.h"

// 生命体征数据结构
typedef struct 
{
    float heartrate;
    float respiratory;
    int64_t timestamp_ms;
} vital_sign_t;

class Ware_Radar_Manager {
public:
    using VitalSignCallback = std::function<void(const vital_sign_t&)>;

    // 构造函数/析构函数
    Ware_Radar_Manager(const char* dev, int baudrate);
    ~Ware_Radar_Manager();

    // 设置回调（可选）
    void setVitalSignCallback(VitalSignCallback cb) { vital_callback_ = cb; }

    // 获取当前值
    float getHeartRate();
    float getRespiratoryRate();

    // 设置窗口大小
    void setWindow(float seconds) { window_seconds_ = seconds; }

    // 统计信息
    void print_stats();
    void read_thread_join();

private:
    // 线程函数
    void receive_loop();
    void parse_loop();
    
    // 帧解析
    size_t parse_frames(uint8_t* data, size_t len);
    bool validate_frame(uint8_t* data, size_t len, size_t start, 
                        uint16_t& id, uint16_t& type, uint16_t& data_len);
    
    // 数据处理
    void addData(std::deque<float>& buffer, std::deque<int64_t>& timestamps,
                 float value, int64_t now);
    float getFilteredValue(const std::deque<float>& buffer,
                           const std::deque<int64_t>& timestamps);
    int64_t getTimestamp();

    // 串口
    Uart_Manager ware_radar_uart;

    // 线程
    std::thread read_thread;
    std::thread parse_thread;
    std::mutex buffer_mutex;
    std::condition_variable cv_;
    std::atomic<bool> running;

    // 双缓冲区
    std::vector<uint8_t> read_buffer;
    std::vector<uint8_t> process_buffer;

    // 数据存储（带时间戳）
    std::deque<float> heart_buffer_;
    std::deque<float> resp_buffer_;
    std::deque<int64_t> heart_time_;
    std::deque<int64_t> resp_time_;
    std::mutex data_mutex_;

    // 参数
    float window_seconds_ = 5.0f;

    // 统计
    uint32_t total_received = 0;
    uint32_t total_frames = 0;
    uint32_t total_errors = 0;

    // 回调
    VitalSignCallback vital_callback_;
};

#endif // _WARE_RADAR_H_