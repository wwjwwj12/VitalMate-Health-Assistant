#include "health_remind.h"
#include "ui.h"
#include <cstdio>
#include <algorithm>

/* ── 动画 (SquareLine 生成) ── */
extern lv_anim_t* healthreminddown_Animation(lv_obj_t*, int);
extern lv_anim_t* healthremindup_Animation(lv_obj_t*, int);

/* ── 标签 ── */
extern lv_obj_t* ui_HealthremindLabel1;
extern lv_obj_t* ui_HealthremindLabel2;

/* ============================================================================
 * 单例
 * ============================================================================ */
HealthRemindManager& HealthRemindManager::instance() {
    static HealthRemindManager mgr;
    return mgr;
}

/* ============================================================================
 * 添加/更新
 * ============================================================================ */
void HealthRemindManager::add(const std::string& id, const std::string& msg, int prio) {
    std::lock_guard<std::mutex> lock(mtx_);
    for (auto& e : events_) {
        if (e.id == id) { e.msg = msg; e.priority = prio; return; }
    }
    events_.push_back({id, msg, prio});
    // 按优先级降序
    std::sort(events_.begin(), events_.end(),
        [](const RemindEvent& a, const RemindEvent& b) { return a.priority > b.priority; });
    printf("[提醒] 添加事件: %s (优先级=%d)\n", id.c_str(), prio);
}

void HealthRemindManager::update(const std::string& id, const std::string& msg) {
    std::lock_guard<std::mutex> lock(mtx_);
    for (auto& e : events_) {
        if (e.id == id) { e.msg = msg; return; }
    }
}

void HealthRemindManager::remove(const std::string& id) {
    std::lock_guard<std::mutex> lock(mtx_);
    events_.erase(
        std::remove_if(events_.begin(), events_.end(),
            [&](const RemindEvent& e) { return e.id == id; }),
        events_.end());
    printf("[提醒] 删除事件: %s\n", id.c_str());
}

void HealthRemindManager::clear() {
    std::lock_guard<std::mutex> lock(mtx_);
    events_.clear();
    cur_index_ = 0;
}

/* ============================================================================
 * 每秒 tick — 轮流翻动播报
 * ============================================================================ */
void HealthRemindManager::tick() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (events_.empty()) return;

    tick_count_++;
    if (tick_count_ < kTickInterval) return;
    tick_count_ = 0;

    // 轮转到下一个事件
    if (cur_index_ >= (int)events_.size()) cur_index_ = 0;
    const auto& ev = events_[cur_index_];
    cur_index_ = (cur_index_ + 1) % events_.size();

    // 交替显示 label1/label2
    if (toggle_) {
        // label1 下降 → label2 从上方滑入
        lv_label_set_text(ui_HealthremindLabel2, ev.msg.c_str());
        healthreminddown_Animation(ui_HealthremindLabel1, 0);
        lv_obj_set_y(ui_HealthremindLabel2, -50);
        healthremindup_Animation(ui_HealthremindLabel2, 0);
    } else {
        // label2 下降 → label1 从上方滑入
        lv_label_set_text(ui_HealthremindLabel1, ev.msg.c_str());
        healthreminddown_Animation(ui_HealthremindLabel2, 0);
        lv_obj_set_y(ui_HealthremindLabel1, -50);
        healthremindup_Animation(ui_HealthremindLabel1, 0);
    }
    toggle_ = !toggle_;
}

/* C 包装, 供 lvgl_manager 调用 */
extern "C" void health_remind_tick(void) {
    HealthRemindManager::instance().tick();
}
