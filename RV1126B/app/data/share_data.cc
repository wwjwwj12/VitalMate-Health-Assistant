#include "share_data.h"
#include <fstream>
#include <algorithm>
#include <chrono>
#include <cmath>
#include "main.h"

SharedData::SharedData() {
}

// ========== 姿态数据接口 ==========

bool SharedData::getPoseData(YOLOv8_pose_result& out) const {
    std::lock_guard<std::mutex> lock(mtx_);
    out = pose_data_;
    return true;
}
bool SharedData::getPoseFrame(cv::Mat& frame) const{
    std::lock_guard<std::mutex> lock(mtx_);
    pose_frame_.copyTo(frame);
    return true;
}
void SharedData::setPoseData(const cv::Mat& frame, const YOLOv8_pose_result& data) {
    std::lock_guard<std::mutex> lock(mtx_);

    frame.copyTo(pose_frame_);

    if (data.result.empty()) {
        pose_data_.result.clear();
        return;
    }

    // ---- 单人检测 → 有校准则对比, 不匹配也剔除 ----
    if (data.result.size() == 1) {
        PostureCalibData calib = posture_calib_;
        const auto& r = data.result[0];
        if (calib.valid) {
            float cx = (r.box.left + r.box.right) * 0.5f;
            float cy = (r.box.top + r.box.bottom) * 0.5f;
            float area = (float)((r.box.right - r.box.left) * (r.box.bottom - r.box.top));
            float ref_area = (float)(calib.ref_bbox_w * calib.ref_bbox_h);
            float ref_diag = sqrtf((float)(calib.ref_bbox_w * calib.ref_bbox_w +
                                            calib.ref_bbox_h * calib.ref_bbox_h));
            float pos_dist = sqrtf((cx - calib.ref_bbox_cx) * (cx - calib.ref_bbox_cx) +
                                    (cy - calib.ref_bbox_cy) * (cy - calib.ref_bbox_cy));
            float pos_ratio = pos_dist / (ref_diag + 1.0f);
            float area_ratio = area / (ref_area + 1.0f);
            float area_dev = fabsf(logf(area_ratio + 0.001f));

            // 严格筛选: 位置/面积必须在校准附近, 关键点必须完整
            if (pos_ratio > 0.3f || area_dev > 0.5f) {
                pose_data_.result.clear();
                pose_data_.person_bbox = {0,0,0,0};
                SD_DEBUG_POSE("单人剔除 pos=" << pos_ratio << " area_dev=" << area_dev);
                return;
            }
            // 5个关键点(鼻+双眼+双肩)至少4个置信度>0.3才接受
            int kp_ok = (r.keypoints[0][2] > 0.3f) + (r.keypoints[1][2] > 0.3f) +
                        (r.keypoints[2][2] > 0.3f) + (r.keypoints[5][2] > 0.3f) +
                        (r.keypoints[6][2] > 0.3f);
            if (kp_ok < 4) {
                pose_data_.result.clear();
                pose_data_.person_bbox = {0,0,0,0};
                SD_DEBUG_POSE("单人kp不足 kp_ok=" << kp_ok);
                return;
            }
        }
        pose_data_.result.clear();
        pose_data_.result.push_back(data.result[0]);
        pose_data_.person_bbox = data.result[0].box;
        return;
    }

    // ---- 多人检测 → 根据校准信息筛选用户 ----
    PostureCalibData calib = posture_calib_;  // ★ 拷贝, 避免跨锁引用

    if (!calib.valid) {
        // 无校准基线, 回退到最大面积法
        int max_area = 0;
        size_t best_idx = 0;
        for (size_t i = 0; i < data.result.size(); i++) {
            int w = data.result[i].box.right - data.result[i].box.left;
            int h = data.result[i].box.bottom - data.result[i].box.top;
            int area = w * h;
            if (area > max_area) { max_area = area; best_idx = i; }
        }
        pose_data_.result.clear();
        pose_data_.result.push_back(data.result[best_idx]);
        pose_data_.person_bbox = data.result[best_idx].box;
        return;
    }

    // ---- 校准参考值 ----
    float ref_cx = (float)calib.ref_bbox_cx;
    float ref_cy = (float)calib.ref_bbox_cy;
    float ref_w  = (float)calib.ref_bbox_w;
    float ref_h  = (float)calib.ref_bbox_h;
    float ref_area = ref_w * ref_h;
    float ref_diag = sqrtf(ref_w * ref_w + ref_h * ref_h);

    float best_score = 1e9f;
    size_t best_idx  = 0;

    for (size_t i = 0; i < data.result.size(); i++) {
        const auto& r = data.result[i];
        int w = r.box.right - r.box.left;
        int h = r.box.bottom - r.box.top;

        float cx   = (r.box.left + r.box.right)  * 0.5f;
        float cy   = (r.box.top  + r.box.bottom) * 0.5f;
        float area = (float)(w * h);

        // ① 位置距离分 (归一化: 相对校准框对角线)
        float pos_dist = sqrtf((cx - ref_cx) * (cx - ref_cx) +
                               (cy - ref_cy) * (cy - ref_cy));
        float pos_score = pos_dist / (ref_diag + 1.0f);

        // ② 面积比率偏差分 (log对称)
        float area_ratio  = area / (ref_area + 1.0f);
        float area_score  = fabsf(logf(area_ratio + 0.001f));

        // ③ 关键点置信度分 (鼻子0,左眼1,右眼2,左肩5,右肩6)
        float kp_conf = 0;
        int   key_idx[] = {0, 1, 2, 5, 6};
        for (int ki : key_idx) {
            if (r.keypoints[ki][2] > 0.3f) {
                kp_conf += r.keypoints[ki][2];
            }
        }
        float kp_score = 1.0f - (kp_conf / 5.0f);

        // ④ 面部几何合理性分
        float face_geom = 0;
        float nose_c = r.keypoints[0][2], le_c = r.keypoints[1][2], re_c = r.keypoints[2][2];

        if (nose_c > 0.3f && le_c > 0.3f && re_c > 0.3f) {
            float eye_mx = (r.keypoints[1][0] + r.keypoints[2][0]) * 0.5f;
            float eye_my = (r.keypoints[1][1] + r.keypoints[2][1]) * 0.5f;
            float eye_dist = sqrtf((r.keypoints[1][0] - r.keypoints[2][0]) *
                                    (r.keypoints[1][0] - r.keypoints[2][0]) +
                                    (r.keypoints[1][1] - r.keypoints[2][1]) *
                                    (r.keypoints[1][1] - r.keypoints[2][1]));
            float nose_below = r.keypoints[0][1] - eye_my;
            float nose_lr_dev = fabsf(r.keypoints[0][0] - eye_mx) / (eye_dist + 1.0f);

            if (nose_below < eye_dist * 0.1f)    face_geom += 0.35f;
            if (nose_below > eye_dist * 3.0f)    face_geom += 0.25f;
            if (nose_lr_dev > 1.0f)              face_geom += 0.25f;
        } else {
            face_geom += 0.5f;
        }

        // 综合评分 (加权)
        float score = pos_score  * 0.20f
                    + area_score * 0.30f
                    + kp_score   * 0.25f
                    + face_geom  * 0.25f;

        if (score < best_score) {
            best_score = score;
            best_idx  = i;
        }
    }

    // ★ 最佳评分超过阈值 → 没人匹配校准, 直接返回空
    if (best_score > 0.35f) {
        pose_data_.result.clear();
        pose_data_.person_bbox = {0,0,0,0};
        SD_DEBUG_POSE("no match best=" << best_score);
        return;
    }

    pose_data_.result.clear();
    pose_data_.result.push_back(data.result[best_idx]);
    pose_data_.person_bbox = data.result[best_idx].box;
}

// ========== 双目帧接口 ==========

void SharedData::setStereoFrames(const cv::Mat& left_rect, const cv::Mat& right_rect)
{
    std::lock_guard<std::mutex> lock(mtx_);
    left_rect.copyTo(left_rect_);
    right_rect.copyTo(right_rect_);
    SD_DEBUG_POSE("setStereoFrames: L=" << left_rect.cols << "x" << left_rect.rows
                  << " R=" << right_rect.cols << "x" << right_rect.rows);
}
bool SharedData::getStereoFrames(cv::Mat& left_rect, cv::Mat& right_rect) const
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (left_rect_.empty() || right_rect_.empty()) return false;
    left_rect_.copyTo(left_rect);
    right_rect_.copyTo(right_rect);
    return true;
}
bool SharedData::getLeftRectified(cv::Mat& frame) const
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (left_rect_.empty()) return false;
    left_rect_.copyTo(frame);
    return true;
}
bool SharedData::getRightRectified(cv::Mat& frame) const
{
    std::lock_guard<std::mutex> lock(mtx_);
    if (right_rect_.empty()) return false;
    right_rect_.copyTo(frame);
    return true;
}

// ========== 目标检测接口 ==========

bool SharedData::getOdData(YOLOv8_od_result& out) const {
    std::lock_guard<std::mutex> lock(mtx_);
    out = od_data_;
    return true;
}
bool SharedData::getOdFrame(cv::Mat& frame) const{
    std::lock_guard<std::mutex> lock(mtx_);
    od_frame_.copyTo(frame);
    return true;
}
void SharedData::setOdData(const cv::Mat& frame,const YOLOv8_od_result& data) {
    std::lock_guard<std::mutex> lock(mtx_);
    frame.copyTo(od_frame_);
    od_data_ = data;
    SD_DEBUG_OD("setOdData: result_count=" << data.result.size());
}

// ========== 系统时间 ==========

void SharedData::time_getcurrent(tm& time) const{
    std::lock_guard<std::mutex> lock(mtx_);
    time=timer;
}
void SharedData::time_getcurrent_stamp(time_t& time) const{
    std::lock_guard<std::mutex> lock(mtx_);
    time=time_stamp;
}
void SharedData::time_setcurrent(const time_t& time){
    std::lock_guard<std::mutex> lock(mtx_);
    time_stamp=time;
    timer=*localtime(&time);
    SD_DEBUG_TIME("time_setcurrent: ts=" << time);
}

// ========== 喝水数据存储（纯记录，逻辑由 DrinkManager 管理）==========

void SharedData::Drink_add_onece(void) {
    drinking_data_.today_count++;
    drinking_data_.last_drink_time = time_stamp;
}

void SharedData::Drink_set_interval(const int& interval) {
    drinking_data_.interval_option = interval;
}

void SharedData::Drink_update_day(void) {
    DailyDrinkRecord today_history;
    today_history.date  = (timer.tm_year + 1900) * 10000 + (timer.tm_mon + 1) * 100 + timer.tm_mday;
    today_history.count = drinking_data_.today_count;
    history.push_back(today_history);
}

// ---- 久坐数据 ----
void SharedData::setSedentaryEnabled(bool en) {
    std::lock_guard<std::mutex> lock(mtx_);
    sedentary_data_.remind_enabled = en;
}
void SharedData::setSedentaryInterval(int option) {
    std::lock_guard<std::mutex> lock(mtx_);
    if (option >= 0 && option < 6) sedentary_data_.interval_option = option;
}
void SharedData::setSedentarySitTime(int cur, int today) {
    std::lock_guard<std::mutex> lock(mtx_);
    sedentary_data_.current_sit_min = cur;
    sedentary_data_.today_sit_min   = today;
}

// ---- 姿态校准 ----

const PostureCalibData& SharedData::getPostureCalib() const {
    std::lock_guard<std::mutex> lock(mtx_);
    return posture_calib_;
}

void SharedData::setPostureCalib(const PostureCalibData& data) {
    std::lock_guard<std::mutex> lock(mtx_);
    posture_calib_ = data;
    posture_calib_.valid = true;
}

static uint32_t pcalib_checksum(const PostureCalibData& d) {
    uint32_t sum = 0;
    const uint8_t* p = (const uint8_t*)&d;
    for (size_t i = 0; i < offsetof(PostureCalibData, checksum); i++) sum += p[i];
    return sum;
}

bool SharedData::postureCalibSave() {
    PostureCalibData out = posture_calib_;
    out.magic = PCALIB_MAGIC; out.version = PCALIB_VERSION;
    out.checksum = 0;
    out.checksum = pcalib_checksum(out);
    FILE* f = fopen(PCALIB_FILE_PATH, "wb");
    if (!f) return false;
    fwrite(&out, sizeof(out), 1, f);
    fclose(f);
    printf("[PCalib] saved\n");
    return true;
}

bool SharedData::postureCalibLoad() {
    FILE* f = fopen(PCALIB_FILE_PATH, "rb");
    if (!f) return false;
    PostureCalibData in;
    if (fread(&in, sizeof(in), 1, f) != 1) { fclose(f); return false; }
    fclose(f);
    if (in.magic != PCALIB_MAGIC || in.version != PCALIB_VERSION) return false;
    uint32_t chk = in.checksum; in.checksum = 0;
    if (chk != pcalib_checksum(in)) return false;
    posture_calib_ = in; posture_calib_.valid = true;
    printf("[PCalib] loaded: pos=(%d,%d)\n", in.ref_bbox_cx, in.ref_bbox_cy);
    return true;
}

// ---- 校准预览 ----

void SharedData::setCalibFrame(const cv::Mat& frame) {
    std::lock_guard<std::mutex> lock(mtx_);
    frame.copyTo(calib_frame_);
}

bool SharedData::getCalibFrame(cv::Mat& frame) const {
    std::lock_guard<std::mutex> lock(mtx_);
    if (calib_frame_.empty()) return false;
    calib_frame_.copyTo(frame);
    return true;
}

void SharedData::setCalibPreviewActive(bool active) {
    calib_preview_active_ = active;
}

bool SharedData::isCalibPreviewActive() const {
    return calib_preview_active_;
}

