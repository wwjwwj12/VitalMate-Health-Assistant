#ifndef _HEALTH_REMIND_H_
#define _HEALTH_REMIND_H_

#include <string>
#include <vector>
#include <map>
#include <mutex>

/* ============================================================================
 * HealthRemindManager — 健康要紧事件播报
 *
 * 维护事件队列, 通过 ui_HealthremindLabel1/2 轮流翻动展示。
 * 每个事件有 ID, 消息, 优先级。支持注册/删除/修改。
 *
 * 用法:
 *   HealthRemindManager::instance().add("drink", "喝水提醒: 已过40分钟", 5);
 *   HealthRemindManager::instance().update("drink", "喝水提醒: 已过50分钟");
 *   HealthRemindManager::instance().remove("drink");
 *   HealthRemindManager::instance().tick();  // 放在 my_callback 中调用
 * ============================================================================ */

struct RemindEvent {
    std::string id;       // 唯一标识, 如 "drink", "sedentary", "posture"
    std::string msg;      // 展示文本
    int  priority = 0;    // 越高越靠前
};

class HealthRemindManager {
public:
    static HealthRemindManager& instance();

    /* 添加或更新事件 */
    void add(const std::string& id, const std::string& msg, int prio = 0);

    /* 仅更新消息 (保留优先级) */
    void update(const std::string& id, const std::string& msg);

    /* 删除事件 */
    void remove(const std::string& id);

    /* 清除所有事件 */
    void clear();

    /* 每秒调用, 驱动播报 */
    void tick();

private:
    HealthRemindManager() = default;

    std::vector<RemindEvent> events_;
    mutable std::mutex mtx_;

    int  tick_count_  = 0;
    int  cur_index_   = 0;    // 当前播报的事件在 events_ 中的下标
    bool toggle_      = false; // 当前显示 label1(true) 还是 label2(false)

    static constexpr int kTickInterval = 6;  // 每6秒切换
};

#endif
