#include "sedentary_detect.h"
#include "main.h"
#include <cstdio>
#include <cmath>
#include <ctime>

// ==================== SedentaryManager 实现 ====================

SedentaryManager& SedentaryManager::instance() {
    static SedentaryManager mgr;
    return mgr;
}

void SedentaryManager::recalc_remind_time() {
    next_remind_time_ = time(nullptr) + interval_seconds();
}

// ---- 检测用户是否在工位上坐着 ----
// 注意: 此函数不加锁, 仅读取 shared_data (shared_data 内部自行加锁)
bool SedentaryManager::is_user_sitting() {
    static int diag_cnt = 0;
    bool diag = (++diag_cnt % 5 == 1);

    YOLOv8_pose_result pose;
    if (!shared_data.getPoseData(pose) || pose.result.empty()) {
        if (diag) D_SEDENT_DETECT("❌ 无pose数据");
        return false;
    }

    const auto& bb = pose.person_bbox;
    int w = bb.right - bb.left;
    int h = bb.bottom - bb.top;
    if (w <= 0 || h <= 0) {
        if (diag) D_SEDENT_DETECT("❌ bbox无效");
        return false;
    }

    // ★ 关键点验证 — 过滤模型误检 (背景被当成"人")
    // 真人正脸一定有鼻子和至少一只眼睛的高置信度关键点
    const auto& kp = pose.result[0].keypoints;
    float nose_c = kp[0][2];
    float leye_c = kp[1][2];
    float reye_c = kp[2][2];
    float lsho_c = kp[5][2];
    float rsho_c = kp[6][2];

    bool has_face = (nose_c > 0.4f) && (leye_c > 0.3f || reye_c > 0.3f);
    bool has_shoulder = (lsho_c > 0.3f || rsho_c > 0.3f);
    int kp_ok = (nose_c > 0.4f) + (leye_c > 0.3f) + (reye_c > 0.3f) + (lsho_c > 0.3f) + (rsho_c > 0.3f);

    // if (diag) D_SEDENT_DETECT("kp: 鼻=%.2f 左眼=%.2f 右眼=%.2f 左肩=%.2f 右肩=%.2f [face=%d sho=%d ok=%d/5]",
    //                           nose_c, leye_c, reye_c, lsho_c, rsho_c, has_face, has_shoulder, kp_ok);

    if (kp_ok < 3) {
        // if (diag) D_SEDENT_DETECT("❌ 关键点不足 (需≥3/5, 实际%d) → 误检/非真人", kp_ok);
        return false;
    }

    float cx = (bb.left + bb.right) * 0.5f;
    float cy = (bb.top + bb.bottom) * 0.5f;
    float area = (float)(w * h);

    // ★ 拷贝校准数据, 避免持有跨锁引用
    PostureCalibData calib = shared_data.getPostureCalib();
    if (!calib.valid) {
        if (diag) D_SEDENT_DETECT("✅ 无校准, 有人即坐");
        return true;
    }

    float ref_diag = sqrtf((float)(calib.ref_bbox_w * calib.ref_bbox_w +
                                    calib.ref_bbox_h * calib.ref_bbox_h));
    float pos_dist = sqrtf((cx - calib.ref_bbox_cx) * (cx - calib.ref_bbox_cx) +
                            (cy - calib.ref_bbox_cy) * (cy - calib.ref_bbox_cy));
    float ref_area = (float)(calib.ref_bbox_w * calib.ref_bbox_h);
    float area_ratio = area / (ref_area + 1.0f);
    float pos_ok = pos_dist / (ref_diag + 1.0f);

    if (pos_dist > ref_diag * 0.6f) {
        // if (diag) D_SEDENT_DETECT("❌ 位置偏离: dist=%.0f limit=%.0f (%.2f倍)",
        //                           pos_dist, ref_diag * 0.6f, pos_ok);
        return false;
    }
    if (area_ratio < 0.3f || area_ratio > 3.0f) {
        // if (diag) D_SEDENT_DETECT("❌ 面积不匹配: cur=%.0f ref=%.0f ratio=%.2f",
        //                           area, ref_area, area_ratio);
        return false;
    }

    // if (diag) D_SEDENT_DETECT("✅ 用户坐着: pos=%.2f area=%.2f kp=%d/5",
    //                           pos_ok, area_ratio, kp_ok);
    return true;
}

// ---- 每秒 tick ----

void SedentaryManager::tick(time_t now_sec) {
    std::lock_guard<std::mutex> lock(mtx_);

    // ★ 从 SharedData 读取配置
    SedentaryData cfg = shared_data.getSedentaryData();
    enabled_ = cfg.remind_enabled;
    interval_option_ = cfg.interval_option;

    if (!enabled_) return;

    bool sitting = is_user_sitting();

    switch (state_) {

    case IDLE:
        if (sitting) {
            state_ = SITTING;
            sit_start_time_ = now_sec;
            accumulated_sec_ = 0;
            recalc_remind_time();
#ifdef SEDENTARY_INTERVAL_SECONDS
            D_SEDENT("开始计时, 间隔=%d秒", kIntervalValues[interval_option_]);
#else
            D_SEDENT("开始计时, 间隔=%d分钟", kIntervalValues[interval_option_]);
#endif
        } else {
            static int idle_cnt = 0;
            if (++idle_cnt % 10 == 1)
                D_SEDENT("IDLE: 未检测到用户, 等待中... (开关=%s)",
                         enabled_ ? "开" : "关");
        }
        break;

    case SITTING: {
        if (sitting) {
            accumulated_sec_ = now_sec - sit_start_time_;
            static int tick_cnt = 0;
            tick_cnt++;
            if (tick_cnt % 10 == 1) {
#ifdef SEDENTARY_INTERVAL_SECONDS
                D_SEDENT("已坐 %lld秒 / %d秒",
                         (long long)accumulated_sec_, kIntervalValues[interval_option_]);
#else
                D_SEDENT("已坐 %lld秒 / %d分钟",
                         (long long)accumulated_sec_, kIntervalValues[interval_option_]);
#endif
            }
            if (accumulated_sec_ >= interval_seconds()) {
                state_ = REMINDING;
                remind_elapsed_ = 0;
                ui_event_queue.push(EventType::UI_SEDENTARY_REMIND);
                D_SEDENT("🔔 >>> 触发久坐提醒! (已坐%lld秒) <<<", (long long)accumulated_sec_);
            }
        } else {
            state_ = AWAY;
            away_start_time_ = now_sec;
            D_SEDENT("用户离开工位, 开始计时离开...");
        }
        break;
    }

    case AWAY: {
        int64_t away_sec = now_sec - away_start_time_;

        if (sitting) {
            if (away_sec <= kAwayTimeoutSec) {
                state_ = SITTING;
                D_SEDENT("短时离开(%lld秒), 继续累计 (已坐%lld秒)",
                         (long long)away_sec, (long long)accumulated_sec_);
            } else {
                state_ = SITTING;
                sit_start_time_ = now_sec;
                accumulated_sec_ = 0;
                recalc_remind_time();
                D_SEDENT("离开%lld秒>%d秒, 重置计时",
                         (long long)away_sec, kAwayTimeoutSec);
            }
        } else {
            if (away_sec > kAwayTimeoutSec) {
                state_ = IDLE;
                int64_t saved = accumulated_sec_;
                today_sit_sec_ += accumulated_sec_;
                accumulated_sec_ = 0;
                away_start_time_ = 0;
                D_SEDENT("离开超时(%lld秒), 本次久坐结束 (累计%lld秒)",
                         (long long)away_sec, (long long)saved);
                if (saved > 60) {
                    ui_event_queue.push(EventType::UI_SEDENTARY_STAND);
                    D_SEDENT("🎉 站立成功!");
                }
            }
        }
        break;
    }

    case REMINDING:
        remind_elapsed_++;
        if (remind_elapsed_ >= kAutoIgnoreTimeout) {
            state_ = COOLDOWN;
            remind_elapsed_ = 0;
            accumulated_sec_ = 0;
            recalc_remind_time();
            D_SEDENT("⏰ 提醒超时, 自动忽略");
        }
        break;

    case COOLDOWN:
        if (sitting) {
            state_ = SITTING;
            sit_start_time_ = now_sec;
            accumulated_sec_ = 0;
            recalc_remind_time();
            D_SEDENT("重新开始计时");
        }
        break;
    }

    // ★ 同步计时到 SharedData
    int cur = (state_ == SITTING || state_ == AWAY) ? (int)(accumulated_sec_ / 60) : 0;
    int today = (int)((today_sit_sec_ + accumulated_sec_) / 60);
    shared_data.setSedentarySitTime(cur, today);
}

// ---- 控制 ----

void SedentaryManager::enable() {
    std::lock_guard<std::mutex> lock(mtx_);
    enabled_ = true;
    state_ = IDLE;
    accumulated_sec_ = 0;
    recalc_remind_time();
    D_SEDENT("✅ 久坐提醒: 开启");
}

void SedentaryManager::disable() {
    std::lock_guard<std::mutex> lock(mtx_);
    enabled_ = false;
    state_ = IDLE;
    D_SEDENT("⛔ 久坐提醒: 关闭");
}

bool SedentaryManager::is_enabled() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return enabled_;
}

void SedentaryManager::set_interval(int option) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (option < 0) option = 0;
    if (option > 5) option = 5;
    interval_option_ = option;
    recalc_remind_time();
#ifdef SEDENTARY_INTERVAL_SECONDS
    D_SEDENT("⏱ 间隔变更: %d秒", kIntervalValues[option]);
#else
    D_SEDENT("⏱ 间隔变更: %d分钟", kIntervalValues[option]);
#endif
}

// ---- 用户操作 ----

void SedentaryManager::on_stand_up() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!enabled_) return;

    int64_t saved = accumulated_sec_;
    today_sit_sec_ += accumulated_sec_;
    accumulated_sec_ = 0;
    state_ = COOLDOWN;
    recalc_remind_time();
    D_SEDENT("🚶 用户起身活动 (本次累计%lld秒)", (long long)saved);
}

void SedentaryManager::on_ignore() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!enabled_) return;

    accumulated_sec_ = 0;
    state_ = COOLDOWN;
    recalc_remind_time();
    D_SEDENT("🚫 用户忽略提醒");
}

void SedentaryManager::on_snooze() {
    std::lock_guard<std::mutex> lock(mtx_);
    if (!enabled_) return;

    next_remind_time_ = time(nullptr) + 300;  // 5分钟后
    state_ = IDLE;
    accumulated_sec_ = 0;
    D_SEDENT("⏳ 推迟5分钟");
}

// ---- 数据查询 ----

int SedentaryManager::interval_option() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return interval_option_;
}

int SedentaryManager::interval_minutes() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return kIntervalValues[interval_option_];
}

bool SedentaryManager::remind_enabled() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return enabled_;
}

int SedentaryManager::current_sit_minutes() const {
    std::lock_guard<std::mutex> lock(mtx_);
    if (state_ == SITTING || state_ == AWAY) {
        return (int)(accumulated_sec_ / 60);
    }
    return 0;
}

int SedentaryManager::total_sit_minutes() const {
    std::lock_guard<std::mutex> lock(mtx_);
    int64_t total = today_sit_sec_ + accumulated_sec_;
    return (int)(total / 60);
}
