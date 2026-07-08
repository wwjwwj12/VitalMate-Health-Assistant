#include "main.h"
#include "ai_thread.h"
#include "drink_detect.h"

// ==================== DrinkManager 实现 ====================

DrinkManager& DrinkManager::instance() {
    static DrinkManager mgr;
    return mgr;
}

void DrinkManager::recalc_next_remind() {
    next_remind_time_ = time(nullptr) + interval_seconds();
    cooldown_         = true;
    cooldown_ticks_   = 0;
    state_            = IDLE;
    remind_elapsed_   = 0;
    D_DRINK("🔄 下次提醒: " << interval_seconds() << "秒后");
}

// ---- 每秒 tick ----

void DrinkManager::tick(time_t now_sec) {
    std::lock_guard<std::mutex> lock(mtx_);

    if (!enabled_) return;

    if (cooldown_) {
        cooldown_ticks_++;
        if (cooldown_ticks_ >= kCooldownSec) {
            cooldown_ = false;
            cooldown_ticks_ = 0;
        }
        return;
    }

    switch (state_) {
    case IDLE: {
        static int tick_cnt = 0;
        tick_cnt++;
        if (tick_cnt % 10 == 0) {   // 每10秒打印一次
            int64_t remain = next_remind_time_ - now_sec;
            D_DRINK("⏲ 距下次提醒: " << remain << "秒");
        }
        if (now_sec >= next_remind_time_) {
            state_          = REMINDING;
            remind_elapsed_ = 0;
            ui_event_queue.push(EventType::UI_DRINK_REMIND);
            D_DRINK("🔔 >>> 触发喝水提醒 <<<");
        }
        break;
    }

    case REMINDING:
        remind_elapsed_++;
        if (remind_elapsed_ >= kAutoIgnoreTimeout) {
            today_skip_count_++;
            state_ = IDLE;
            remind_elapsed_ = 0;
            recalc_next_remind();
            D_DRINK("⏰ 提醒超时，自动忽略");
        }
        break;
    }
}

// ---- 控制 ----

void DrinkManager::enable() {
    std::lock_guard<std::mutex> lock(mtx_);
    enabled_ = true;
    recalc_next_remind();
    D_DRINK("✅ 喝水提醒: 开启");
}

void DrinkManager::disable() {
    std::lock_guard<std::mutex> lock(mtx_);
    enabled_ = false;
    state_ = IDLE;
    D_DRINK("⛔ 喝水提醒: 关闭");
}

bool DrinkManager::is_enabled() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return enabled_;
}

void DrinkManager::set_interval(int option) {
    std::lock_guard<std::mutex> lock(mtx_);
    interval_option_ = option;
    recalc_next_remind();
    D_DRINK("⏱ 间隔变更: " << kIntervalValues[option]
#ifdef DRINK_INTERVAL_SECONDS
            << "秒"
#else
            << "分钟"
#endif
            );
}

// ---- 用户操作 ----

void DrinkManager::on_drink_detected() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!enabled_) return;

    time_t now = time(nullptr);
    today_count_++;
    last_drink_time_ = now;
    recalc_next_remind();
    ui_event_queue.push(EventType::UI_DRINKED);
    D_DRINK("🥤 >>> 检测到喝水! 今日第" << today_count_ << "次 <<<");
}

void DrinkManager::on_ignore() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!enabled_) return;

    today_skip_count_++;
    recalc_next_remind();
    D_DRINK("🚫 用户忽略提醒 (累计" << today_skip_count_ << "次)");
}

void DrinkManager::on_wait_5min() {
    std::lock_guard<std::mutex> lock(mtx_);
    next_remind_time_ = time(nullptr) + kWait5MinSec;
    state_  = IDLE;
    remind_elapsed_ = 0;
    D_DRINK("⏳ 5分钟后再次提醒");
}

// ---- 数据查询 ----

int DrinkManager::today_count() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return today_count_;
}
int DrinkManager::today_skip_count() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return today_skip_count_;
}
int DrinkManager::interval_option() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return interval_option_;
}
int DrinkManager::interval_minutes() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return kIntervalValues[interval_option_];
}
bool DrinkManager::remind_enabled() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return enabled_;
}
int64_t DrinkManager::last_drink_time() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return last_drink_time_;
}
int64_t DrinkManager::next_remind_time() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return next_remind_time_;
}

// ==================== 可视化喝水检测 ====================

// ---- 常量 ----
constexpr int kMoveThreshold         = 30;
constexpr int kNoseDistThreshold     = 70;   // 略缩小以减少误判
constexpr int kVerifyTotalFrames     = 6;
constexpr int kRequiredSuccessFrames = 2;

// ---- 状态变量 ----
static int   drink_state         = 0;
static int   verify_frame        = 0;
static int   success_frame       = 0;
static int   cup_no_move_times   = 0;
static int   cup_disappear_times = 0;
static int   cup_appear_count    = 0;   // 杯子连续出现帧数
static cv::Point last_cup_center;

// ---- 辅助函数 ----

static int point_distance(cv::Point a, cv::Point b)
{
    int dx = a.x - b.x;
    int dy = a.y - b.y;
    return (int)sqrt(dx * dx + dy * dy);
}

static cv::Point get_cup_center(const image_rect_t &box)
{
    return cv::Point((box.left + box.right) / 2, (box.top + box.bottom) / 2);
}

static bool get_nose_point(cv::Point &nose)
{
    YOLOv8_pose_result pose_data;
    if (!shared_data.getPoseData(pose_data)) return false;
    nose.x = (int)pose_data.result[0].keypoints[0][0];
    nose.y = (int)pose_data.result[0].keypoints[0][1];
    return true;
}

static void speedup_models() {
    AI_Scheduler.set_task_interval("od_model",   std::chrono::milliseconds(200));
    AI_Scheduler.set_task_interval("pose_model", std::chrono::milliseconds(500));
}

static void restore_models() {
    AI_Scheduler.set_task_interval("od_model",   std::chrono::milliseconds(def_od_mode_interval));
    AI_Scheduler.set_task_interval("pose_model", std::chrono::milliseconds(def_pose_mode_interval));
}

// ---- 主检测 ----

void Drinking_detect(EventType event)
{
    if (!DrinkManager::instance().is_enabled()) return;

    YOLOv8_od_result od_result;
    shared_data.getOdData(od_result);

    std::vector<image_rect_t> cups;
    for (const auto &obj : od_result.result)
    {
        if (obj.cls_id == 0)
            cups.push_back(obj.box);
    }

    switch (drink_state)
    {
    case 0: // 空闲
        if (!cups.empty())
        {
            cup_disappear_times = 0;
            cv::Point cup_center = get_cup_center(cups[0]);

            cup_appear_count++;
            if (cup_appear_count < 2) break;  // 连续2帧才确认, 过滤单帧噪声

            if (last_cup_center.x == 0 && last_cup_center.y == 0)
            {
                drink_state = 2;
                speedup_models();
                D_DRINK("⚡ 杯子出现 → 进入验证");
            }
            else
            {
                drink_state = 1;
                D_DRINK("👀 检测到水杯 → 等待移动");
            }
            last_cup_center = cup_center;
        }
        else
        {
            cup_appear_count = 0;
            cup_disappear_times++;
            if (cup_disappear_times > 4)
                last_cup_center = cv::Point(0, 0);
        }
        break;

    case 1: // 等待杯子移动
        if (!cups.empty())
        {
            cup_disappear_times = 0;
            cv::Point cup_center = get_cup_center(cups[0]);

            int move_dist = point_distance(cup_center, last_cup_center);
            last_cup_center = cup_center;

            if (move_dist > kMoveThreshold)
            {
                cup_no_move_times = 0;
                drink_state = 2;
                speedup_models();
                AI_Scheduler.task_start_now("pose_model");
                D_DRINK("⚡ 杯子移动" << move_dist << "px → 进入验证");
            }
            else
            {
                cup_no_move_times++;
                if (cup_no_move_times > 6)
                {
                    cup_no_move_times = 0;
                    drink_state = 0;
                }
            }
        }
        else
        {
            cup_disappear_times++;
            if (cup_disappear_times > 3)
            {
                drink_state = 0;
                last_cup_center = cv::Point(0, 0);
            }
        }
        break;

    case 2: // 验证喝水
    {
        verify_frame++;

        cv::Point nose;
        cv::Point cup_center_now(0, 0);
        bool has_nose = get_nose_point(nose);
        bool has_cup  = !cups.empty();

        if (has_cup)
            cup_center_now = get_cup_center(cups[0]);

        if (has_cup && has_nose)
        {
            int dist = point_distance(cup_center_now, nose);
            if (dist < kNoseDistThreshold)
            {
                success_frame++;
                D_DRINK("✓ 验证 " << verify_frame << "/" << kVerifyTotalFrames
                        << " 距离" << dist << "px [" << success_frame << "/" << kRequiredSuccessFrames << "]");
            }
        }

        // 早停：达到所需成功帧数
        if (success_frame >= kRequiredSuccessFrames)
        {
            D_DRINK("🎉 >>> 喝水验证成功! (" << success_frame << "/" << verify_frame << "帧) <<<");
            DrinkManager::instance().on_drink_detected();
            restore_models();
            verify_frame  = 0;
            success_frame = 0;
            drink_state   = 0;
            break;
        }

        // 达到最大帧数仍未满足 → 失败
        if (verify_frame >= kVerifyTotalFrames)
        {
            D_DRINK("❌ 验证失败 (" << success_frame << "/" << verify_frame << "帧)");
            restore_models();
            verify_frame  = 0;
            success_frame = 0;
            drink_state   = 0;
        }
        break;
    }
    }
}
