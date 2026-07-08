#ifndef _DRINK_DETECT_H_
#define _DRINK_DETECT_H_

#include <cstdint>
#include <mutex>
#include "event_bus.h"
#include "Debug.h"

// 可视化喝水检测（杯子+鼻子）
void Drinking_detect(EventType event);

// ========== 喝水管理中枢 ==========
// 统一管理：定时提醒 / 开关 / 间隔 / 忽略 / 5分钟后提醒 / 检测到喝水

class DrinkManager {
public:
    static DrinkManager& instance();

    // ---- 每秒 tick（main 线程调用）----
    void tick(time_t now_sec);

    // ---- 控制（控制中心调用）----
    void enable();
    void disable();
    bool is_enabled() const;
    void set_interval(int option);       // 0~8

    // ---- 用户操作（UI 线程 / 语音调用）----
    void on_drink_detected();            // 检测到喝水
    void on_ignore();                    // 点击"忽略"
    void on_wait_5min();                 // 点击"等5分钟"

    // ---- 数据查询（UI 显示用）----
    int  today_count() const;
    int  today_skip_count() const;
    int  interval_option() const;
    int  interval_minutes() const;
    bool remind_enabled() const;         // 总开关状态
    int64_t last_drink_time() const;
    int64_t next_remind_time() const;

private:
    DrinkManager() { recalc_next_remind(); }

    void recalc_next_remind();

    mutable std::mutex mtx_;

    // 控制
    bool    enabled_         = true;
    int     interval_option_ = 1;        // 0~8 对应 interval_minutes[] 索引

    // 计数
    int     today_count_      = 0;
    int     today_skip_count_ = 0;

    // 时间（秒级时间戳）
    int64_t last_drink_time_  = 0;
    int64_t next_remind_time_ = INT64_MAX;

    // 提醒状态
    enum State { IDLE, REMINDING };
    State   state_            = IDLE;
    int     remind_elapsed_   = 0;      // 当前提醒已持续秒数

    // 冷却（提醒/喝水后短时间内不再重复触发）
    bool    cooldown_         = false;
    int     cooldown_ticks_   = 0;

    static constexpr int kIntervalValues[9] = {20, 30, 40, 50, 60, 90, 120, 150, 180};
#ifdef DRINK_INTERVAL_SECONDS
    // 调试模式：间隔单位为秒
    static constexpr int kAutoIgnoreTimeout  = 15;
    static constexpr int kWait5MinSec        = 5;
    static constexpr int kCooldownSec        = 3;
#else
    // 正常模式：间隔单位为分钟
    static constexpr int kAutoIgnoreTimeout  = 120;
    static constexpr int kWait5MinSec        = 300;
    static constexpr int kCooldownSec        = 10;
#endif

    // 获取当前间隔的秒数
    int interval_seconds() const {
        int val = kIntervalValues[interval_option_];
#ifdef DRINK_INTERVAL_SECONDS
        return val;          // 调试：直接使用秒
#else
        return val * 60;    // 正常：分钟转秒
#endif
    }
};

#endif
