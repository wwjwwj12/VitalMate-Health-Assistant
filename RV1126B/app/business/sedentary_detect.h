#ifndef _SEDENTARY_DETECT_H_
#define _SEDENTARY_DETECT_H_

#include <cstdint>
#include <ctime>
#include <mutex>
#include "Debug.h"

// ========== 久坐提醒管理器 ==========
// 逻辑与 DrinkManager 类似:
//   - 每秒 tick 检测用户是否在工位上坐着
//   - 累计久坐时间, 到达间隔后触发提醒
//   - 短暂离开 (≤30s) 不打断累计; 超过 30s 则重置
//   - 提供开关 / 间隔设置 / 查询接口

class SedentaryManager {
public:
    static SedentaryManager& instance();

    // ---- 每秒 tick（main 线程调用）----
    void tick(time_t now_sec);

    // ---- 控制 ----
    void enable();
    void disable();
    bool is_enabled() const;
    void set_interval(int option);       // 0~5

    // ---- 用户操作（UI / 语音调用）----
    void on_stand_up();                  // 用户起身活动, 重置计时
    void on_ignore();                    // 点击"忽略"
    void on_snooze();                    // 推迟5分钟

    // ---- 数据查询（UI 显示用）----
    int  interval_option() const;
    int  interval_minutes() const;
    bool remind_enabled() const;
    int  current_sit_minutes() const;    // 当前已久坐分钟数
    int  total_sit_minutes() const;      // 今日累计久坐分钟数

private:
    SedentaryManager() { recalc_remind_time(); }

    void recalc_remind_time();
    bool is_user_sitting();              // 检测用户是否在工位上坐着

    mutable std::mutex mtx_;

    // 控制
    bool enabled_         = true;
    int  interval_option_ = 0;           // 0~5 对应预设间隔

    // 计时 (秒)
    int64_t sit_start_time_   = 0;       // 本次久坐开始时间戳
    int64_t accumulated_sec_  = 0;       // 本次累计久坐秒数
    int64_t away_start_time_  = 0;       // 离开开始时间戳 (0=未离开)
    int64_t next_remind_time_ = INT64_MAX;

    // 今日累计
    int64_t today_sit_sec_    = 0;

    // 状态
    enum State { IDLE, SITTING, AWAY, REMINDING, COOLDOWN };
    State state_ = IDLE;
    int   remind_elapsed_ = 0;

    // 常量
#ifdef SEDENTARY_INTERVAL_SECONDS
    static constexpr int kIntervalValues[6] = {30, 45, 60, 90, 120, 180}; // 秒 (调试)
    static constexpr int kAwayTimeoutSec     = 3;     // 离开 >3s 重置 (调试)
    static constexpr int kAutoIgnoreTimeout  = 15;    // 提醒超时
    static constexpr int kCooldownSec        = 5;     // 冷却
    int interval_seconds() const { return kIntervalValues[interval_option_]; }
#else
    static constexpr int kIntervalValues[6] = {40, 50, 60, 90, 120, 180}; // 分钟
    static constexpr int kAwayTimeoutSec     = 30;    // 离开 >30s 重置
    static constexpr int kAutoIgnoreTimeout  = 120;   // 提醒超时自动忽略
    static constexpr int kCooldownSec        = 30;    // 提醒/起身后冷却
    int interval_seconds() const { return kIntervalValues[interval_option_] * 60; }
#endif
};

#endif
