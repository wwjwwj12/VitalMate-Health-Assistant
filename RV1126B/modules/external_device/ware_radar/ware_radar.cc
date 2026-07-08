#include <iostream>
#include <algorithm>
#include <chrono>
#include <vector>
#include <deque>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <atomic>
#include "ware_radar.h"

#define SOF_BYTE 0x01

// ==================== 构造/析构 ====================

Ware_Radar_Manager::Ware_Radar_Manager(const char *dev, int baudrate) 
    : ware_radar_uart(dev, baudrate), running(true)
{
    read_buffer.reserve(4096);
    process_buffer.reserve(4096);

    if (ware_radar_uart.isOpen())
    {
        read_thread = std::thread(&Ware_Radar_Manager::receive_loop, this);
        parse_thread = std::thread(&Ware_Radar_Manager::parse_loop, this);
        std::cout << "Ware Radar initialized" << std::endl;
    }
    else
    {
        std::cout << "Ware Radar initialization failed" << std::endl;
    }
}

Ware_Radar_Manager::~Ware_Radar_Manager()
{
    running = false;
    cv_.notify_all();
    if (read_thread.joinable()) read_thread.join();
    if (parse_thread.joinable()) parse_thread.join();
}

// ==================== 辅助函数 ====================

int64_t Ware_Radar_Manager::getTimestamp()
{
    auto now = std::chrono::system_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        now.time_since_epoch()).count();
}

void Ware_Radar_Manager::addData(std::deque<float>& buffer, std::deque<int64_t>& timestamps,
                                  float value, int64_t now)
{
    // 数据有效性检查
    bool valid = false;
    if (&buffer == &heart_buffer_) {
        valid = (value > 20.0f && value < 200.0f);   // 心率有效范围
    } else if (&buffer == &resp_buffer_) {
        valid = (value > 3.0f && value < 50.0f);     // 呼吸有效范围
    }

    if (!valid) {
        return;  // 无效数据不存储
    }

    buffer.push_back(value);
    timestamps.push_back(now);

    // 按窗口清理过期数据
    float window_ms = window_seconds_ * 1000.0f;
    while (!timestamps.empty() && now - timestamps.front() > window_ms) {
        timestamps.pop_front();
        buffer.pop_front();
    }
}

float Ware_Radar_Manager::getFilteredValue(const std::deque<float>& buffer,
                                            const std::deque<int64_t>& timestamps)
{
    if (buffer.size() != timestamps.size() || buffer.empty()) return 0.0f;

    int64_t now = getTimestamp();
    int64_t window_ms = (int64_t)(window_seconds_ * 1000);

    std::vector<float> valid;
    for (size_t i = 0; i < buffer.size(); i++) {
        if (now - timestamps[i] <= window_ms) {
            float v = buffer[i];
            if (&buffer == &heart_buffer_) {
                if (v > 20.0f && v < 200.0f) valid.push_back(v);
            } else {
                if (v > 3.0f && v < 50.0f) valid.push_back(v);
            }
        }
    }

    if (valid.empty()) return 0.0f;

    float sum = 0;
    for (float v : valid) sum += v;
    return sum / valid.size();
}

// ==================== 线程函数 ====================

void Ware_Radar_Manager::receive_loop()
{
    uint8_t batch[512];
    while (running) {
        int n = ware_radar_uart.read(batch, sizeof(batch));
        if (n > 0) {
            std::lock_guard<std::mutex> lock(buffer_mutex);
            read_buffer.insert(read_buffer.end(), batch, batch + n);
            total_received += n;
            cv_.notify_one();
        }
    }
}

void Ware_Radar_Manager::parse_loop()
{
    while (running) {
        {
            std::unique_lock<std::mutex> lock(buffer_mutex);
            cv_.wait(lock, [this] { return !read_buffer.empty() || !running; });
            if (!running) break;
            process_buffer.swap(read_buffer);
        }

        if (!process_buffer.empty()) {
            size_t consumed = parse_frames(process_buffer.data(), process_buffer.size());
            if (consumed > 0) {
                process_buffer.erase(process_buffer.begin(), 
                                    process_buffer.begin() + consumed);
            }
        }
    }
}

// ==================== 帧解析 ====================

bool Ware_Radar_Manager::validate_frame(uint8_t *data, size_t len, size_t start,
                                        uint16_t &id, uint16_t &type, uint16_t &data_len)
{
    if (start + 7 >= len) return false;
    if (data[start] != SOF_BYTE) return false;

    id = (data[start + 1] << 8) | data[start + 2];
    data_len = (data[start + 3] << 8) | data[start + 4];
    if (data_len == 0 || data_len > 200) return false;
    type = (data[start + 5] << 8) | data[start + 6];

    uint8_t head_checksum = 0;
    head_checksum ^= SOF_BYTE;
    head_checksum ^= (id >> 8);
    head_checksum ^= (id & 0xFF);
    head_checksum ^= (data_len >> 8);
    head_checksum ^= (data_len & 0xFF);
    head_checksum ^= (type >> 8);
    head_checksum ^= (type & 0xFF);
    head_checksum = ~head_checksum;
    if (head_checksum != data[start + 7]) return false;

    size_t total_len = 8 + data_len;
    if (start + total_len > len) return false;

    uint8_t data_checksum = 0;
    for (int i = 0; i < data_len; i++) {
        data_checksum ^= data[start + 8 + i];
    }
    data_checksum = ~data_checksum;
    if (data_checksum != data[start + 8 + data_len]) return false;

    return true;
}

size_t Ware_Radar_Manager::parse_frames(uint8_t *data, size_t len)
{
    size_t pos = 0;
    while (pos < len)
    {
        while (pos < len && data[pos] != 0x01) pos++;
        if (pos >= len) break;

        uint16_t id, type, data_len;
        if (validate_frame(data, len, pos, id, type, data_len))
        {
            size_t frame_len = 8 + data_len;
            total_frames++;
            
            int64_t now = getTimestamp();

            switch (type)
            {
            case 0x0A14: // 呼吸
                if (data_len >= 4) {
                    float value = *(float*)(data + pos + 8);
                    std::lock_guard<std::mutex> lock(data_mutex_);
                    addData(resp_buffer_, resp_time_, value, now);
                }
                break;

            case 0x0A15: // 心率
                if (data_len >= 4) {
                    float value = *(float*)(data + pos + 8);
                    {
                        std::lock_guard<std::mutex> lock(data_mutex_);
                        std::cout << "心率:" << value << std::endl;
                        addData(heart_buffer_, heart_time_, value, now);
                    }

                    // 实时回调
                    if (vital_callback_) {
                        vital_sign_t vs;
                        vs.heartrate = getHeartRate();
                        vs.respiratory = getRespiratoryRate();
                        vs.timestamp_ms = now;
                        vital_callback_(vs);
                    }
                }
                break;
                
            default:
                break;
            }
            
            pos += frame_len;
        }
        else
        {
            pos++;
            total_errors++;
        }
    }
    return pos;
}

// ==================== 公共接口 ====================

float Ware_Radar_Manager::getHeartRate()
{
    std::lock_guard<std::mutex> lock(data_mutex_);
    return getFilteredValue(heart_buffer_, heart_time_);
}

float Ware_Radar_Manager::getRespiratoryRate()
{
    std::lock_guard<std::mutex> lock(data_mutex_);
    return getFilteredValue(resp_buffer_, resp_time_);
}

void Ware_Radar_Manager::print_stats()
{
    std::lock_guard<std::mutex> lock(data_mutex_);
    printf("=== Stats ===\n");
    printf("Received: %u bytes, Frames: %u, Errors: %u\n",
           total_received, total_frames, total_errors);
    printf("Heart samples: %zu, Resp samples: %zu\n",
           heart_buffer_.size(), resp_buffer_.size());
    printf("HR: %.1f, RR: %.1f\n",
           getHeartRate(),
           getRespiratoryRate());
}

void Ware_Radar_Manager::read_thread_join()
{
    if (read_thread.joinable()) read_thread.join();
}


int main() {
    // 创建雷达对象，串口设备 /dev/ttyUSB0，波特率 115200
    Ware_Radar_Manager radar("/dev/ttyUSB0", 115200);

    // 设置窗口大小（可选，默认5秒）
    radar.setWindow(5.0f);

    // 设置回调（可选，用于实时接收数据）
    radar.setVitalSignCallback([](const vital_sign_t& vs) {
        // printf("实时回调: HR=%.1f, RR=%.1f\n", vs.heartrate, vs.respiratory);
    });

    // 主循环：每5秒打印一次
    while (true) {
        float hr = radar.getHeartRate();
        float rr = radar.getRespiratoryRate();

        printf("====== 生命体征 ======\n");
        printf("心率: %.1f, 呼吸: %.1f\n", hr, rr);

        std::this_thread::sleep_for(std::chrono::seconds(5));
    }

    return 0;
}