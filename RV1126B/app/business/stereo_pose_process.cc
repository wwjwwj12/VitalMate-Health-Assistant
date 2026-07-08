#include "stereo_pose_process.h"
#include "stereo_calib.h"
#include "share_data.h"
#include "main.h"
#include "lvgl_manager.h"
#include <opencv2/opencv.hpp>
#include <iostream>
#include <chrono>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cstring>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>

/* ============================================================================
 * UDP 图像发送 (通过网线/网络将深度图发到电脑)
 * ============================================================================ */
static int s_udp_fd = -1;
static struct sockaddr_in s_udp_dst;
static const int UDP_IMG_PORT = 12346;
static const char* UDP_IMG_IP = "192.168.0.1";  // 改成你电脑IP!

static void udp_send_image(const cv::Mat& frame) {
    if (frame.empty()) return;
    if (s_udp_fd < 0) {
        s_udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
        if (s_udp_fd >= 0) {
            memset(&s_udp_dst, 0, sizeof(s_udp_dst));
            s_udp_dst.sin_family = AF_INET;
            s_udp_dst.sin_port = htons(UDP_IMG_PORT);
            inet_pton(AF_INET, UDP_IMG_IP, &s_udp_dst.sin_addr);
        }
    }
    if (s_udp_fd < 0) return;

    // JPEG 压缩
    std::vector<uchar> jpg;
    cv::imencode(".jpg", frame, jpg, {cv::IMWRITE_JPEG_QUALITY, 70});
    if (jpg.empty()) return;

    // 每包: 4字节总大小 + 4字节序号 + 数据
    const int MTU = 1400;
    int total = (int)jpg.size();
    int n_packets = (total + MTU - 1) / MTU;
    for (int i = 0; i < n_packets; i++) {
        int offset = i * MTU;
        int chunk = std::min(MTU, total - offset);
        std::vector<uchar> pkt(8 + chunk);
        memcpy(&pkt[0], &total, 4);
        memcpy(&pkt[4], &i, 4);
        memcpy(&pkt[8], &jpg[offset], chunk);
        sendto(s_udp_fd, pkt.data(), pkt.size(), 0,
               (sockaddr*)&s_udp_dst, sizeof(s_udp_dst));
    }
}

// ============================================================================
// 全局 + 参数
// ============================================================================
extern StereoCalib stereo_calib;
extern bool stereo_available;

static const int NUM_DISPARITIES  = 64;
static const int SGBM_BLOCK_SIZE  = 7;
static const int DEPTH_MIN = 300;
static const int DEPTH_MAX = 2500;
static const int MODEL_SIZE = 640;

// ============================================================================
// 结果结构体
// ============================================================================
struct FaceResult {
    bool valid = false;
    cv::Vec3f center;
    cv::Vec3f normal;
    float rmse = 0;
    float angle = 0;
    int   points = 0;
};

struct ShoulderResult {
    bool valid = false;
    std::vector<cv::Point3f> pts;
    float width_3d = 0;
    float roundness = 0;
    float angle = 0;
};

// ============================================================================
// SGBM
// ============================================================================
static cv::Ptr<cv::StereoSGBM> create_sgbm()
{
    return cv::StereoSGBM::create(
        0, NUM_DISPARITIES, SGBM_BLOCK_SIZE,
        8 * 3 * SGBM_BLOCK_SIZE * SGBM_BLOCK_SIZE,
        32 * 3 * SGBM_BLOCK_SIZE * SGBM_BLOCK_SIZE,
        1, 31, 10, 50, 2, cv::StereoSGBM::MODE_SGBM_3WAY);
}

// ============================================================================
// bbox 坐标映射
// ============================================================================
static cv::Rect bbox_to_orig(const image_rect_t &b, int ow, int oh)
{
    float sx = (float)ow / MODEL_SIZE, sy = (float)oh / MODEL_SIZE;
    int x = (int)(b.left * sx), y = (int)(b.top * sy);
    int w = (int)((b.right - b.left) * sx), h = (int)((b.bottom - b.top) * sy);
    int pw = w * 0.20, ph = h * 0.10;
    x -= (NUM_DISPARITIES + pw); y -= ph;
    w += (pw * 2 + 2 * NUM_DISPARITIES); h += ph * 2;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > ow) w = ow - x;
    if (y + h > oh) h = oh - y;
    return cv::Rect(x, y, w, h);
}

// ============================================================================
// 肤色检测 (YCrCb, 参考 pose_detect.py)
// ============================================================================
static cv::Mat skin_mask(const cv::Mat &bgr)
{
    cv::Mat ycrcb, mask;
    cv::cvtColor(bgr, ycrcb, cv::COLOR_BGR2YCrCb);
    cv::inRange(ycrcb, cv::Scalar(0, 135, 80), cv::Scalar(255, 180, 130), mask);
    return mask;
}

// ============================================================================
// 脸部平面 (鼻子+双眼 3点 → 法向量, 稳定可靠)
// ============================================================================
static FaceResult fitFacePlane(const cv::Mat &depth,
                                cv::Point2f nd, cv::Point2f le, cv::Point2f re,
                                double fx, double fy, double cx, double cy)
{
    FaceResult r;
    float ed = cv::norm(le - re);
    if (ed < 5.0f) return r;

    // 单个关键点查深度（窗口中位数）
    auto kp_3d = [&](cv::Point2f p) -> cv::Vec3f {
        int wx = (int)(p.x + 0.5f), wy = (int)(p.y + 0.5f);
        std::vector<float> zs;
        for (int dy = -3; dy <= 3; dy++)
            for (int dx = -3; dx <= 3; dx++) {
                int sx = wx + dx, sy = wy + dy;
                if (sx >= 0 && sx < depth.cols && sy >= 0 && sy < depth.rows) {
                    float z = depth.at<float>(sy, sx);
                    if (z > DEPTH_MIN && z < DEPTH_MAX) zs.push_back(z);
                }
            }
        if (zs.size() < 3) return cv::Vec3f(0, 0, 0);
        std::sort(zs.begin(), zs.end());
        float Z = zs[zs.size() / 2];
        return cv::Vec3f((p.x - cx) * Z / fx, (p.y - cy) * Z / fy, Z);
    };

    cv::Vec3f p_nose = kp_3d(nd);
    cv::Vec3f p_leye = kp_3d(le);
    cv::Vec3f p_reye = kp_3d(re);
    if (p_nose[2] <= 0 || p_leye[2] <= 0 || p_reye[2] <= 0) return r;

    // 面部中心 = 鼻子+双眼均值
    cv::Vec3f ctr = (p_nose + p_leye + p_reye) * (1.0f / 3.0f);

    // 法向量 = 宽度(V) × 高度(H)
    cv::Vec3f V = p_leye - p_reye;                    // 右眼→左眼
    cv::Vec3f H = p_nose - (p_leye + p_reye) * 0.5f; // 眼心→鼻子
    cv::Vec3f nor = V.cross(H);
    float nlen = (float)cv::norm(nor);
    if (nlen < 1e-6f) return r;
    nor /= nlen;
    if (nor[2] < 0) nor = -nor;  // 朝相机

    r.center = ctr;
    r.normal = nor;

    // ---- EMA 时域平滑 ----
    static cv::Vec3f s_ctr(0,0,0), s_nor(0,0,1);
    static bool init = true;
    if (init) { s_ctr = ctr; s_nor = nor; init = false; }
    else {
        s_ctr = s_ctr * 0.6f + ctr * 0.4f;
        if (s_nor.dot(nor) < 0) nor = -nor;
        s_nor = s_nor * 0.6f + nor * 0.4f;
        float n = (float)cv::norm(s_nor); if (n > 1e-6f) s_nor /= n;
    }
    r.center = s_ctr; r.normal = s_nor;

    float nz = std::abs(r.normal[2]); if (nz > 1.0f) nz = 1.0f;
    r.angle = std::acos(nz) * 180.0f / M_PI;
    r.points = 3;
    r.valid = true;
    return r;
}

// ============================================================================
// 肩膀 3D 建模
// ============================================================================
static ShoulderResult fitShoulderLine(const cv::Mat &depth,
                                       cv::Point2f ls, cv::Point2f rs,
                                       double fx, double fy, double cx, double cy)
{
    ShoulderResult r;
    float px_dist = cv::norm(ls - rs);
    if (px_dist < 10.0f) return r;

    int n_div = std::max(10, (int)(px_dist / 5));
    std::vector<cv::Point3f> pts; pts.reserve(n_div + 1);
    for (int i = 0; i <= n_div; i++) {
        float t = (float)i / n_div;
        float px = ls.x + t * (rs.x - ls.x), py = ls.y + t * (rs.y - ls.y);
        std::vector<float> zs;
        for (int dy = -3; dy <= 3; dy++)
            for (int dx = -3; dx <= 3; dx++) {
                int sx = (int)(px + 0.5f) + dx, sy = (int)(py + 0.5f) + dy;
                if (sx >= 0 && sx < depth.cols && sy >= 0 && sy < depth.rows) {
                    float z = depth.at<float>(sy, sx);
                    if (z > DEPTH_MIN && z < DEPTH_MAX) zs.push_back(z);
                }
            }
        if (zs.empty()) continue;
        std::sort(zs.begin(), zs.end());
        float Z = zs[zs.size() / 2];
        pts.push_back(cv::Point3f((px - cx) * Z / fx, (py - cy) * Z / fy, Z));
    }
    if (pts.size() < 3) return r;

    // 异常剔除
    std::vector<bool> good(pts.size(), true);
    for (size_t i = 1; i < pts.size() - 1; i++) {
        float dz_l = std::abs(pts[i].z - pts[i-1].z), dz_r = std::abs(pts[i].z - pts[i+1].z);
        float ref = std::min(pts[i-1].z, pts[i+1].z);
        if (dz_l > std::max(100.0f, ref * 0.2f) && dz_r > std::max(100.0f, ref * 0.2f))
            good[i] = false;
    }
    std::vector<cv::Point3f> cl; for (size_t i = 0; i < pts.size(); i++) if (good[i]) cl.push_back(pts[i]);
    if (cl.size() < 2) return r;
    r.pts = cl;

    r.width_3d = cv::norm(cv::Vec3f(cl[0]) - cv::Vec3f(cl.back()));

    // 圆肩 = 中间 Z < 两端 Z
    float z_ends = (cl.front().z + cl.back().z) * 0.5f;
    float z_mid  = cl[1].z;
    for (size_t i = 2; i < cl.size() - 1; i++) if (cl[i].z < z_mid) z_mid = cl[i].z;
    r.roundness = z_ends - z_mid;

    float sa = std::abs(cl[0].y - cl.back().y) / r.width_3d;
    if (sa > 1.0f) sa = 1.0f;
    r.angle = std::asin(sa) * 180.0f / M_PI;
    r.valid = true;
    return r;
}

// ============================================================================
// UDP 发送（仅发面部平面参数 + 肩膀插值点）
// ============================================================================
static int udp_fd = -1;
static struct sockaddr_in udp_dst;
static const int UDP_PORT = 12345;
static const char *UDP_IP = "192.168.0.1"; // ← 改成你电脑IP

static void udp_send(const FaceResult &fa, const ShoulderResult &sh)
{
    if (udp_fd < 0) return;
    float buf[3 + 6 + 1 + 64 * 3];  // valid(1) + center(3) + normal(3) + n(1) + pts(≤64*3)
    int p = 0;
    buf[p++] = fa.valid ? 1.0f : 0.0f;
    buf[p++] = fa.center[0]; buf[p++] = fa.center[1]; buf[p++] = fa.center[2];
    buf[p++] = fa.normal[0]; buf[p++] = fa.normal[1]; buf[p++] = fa.normal[2];
    int sn = std::min((int)sh.pts.size(), 60);
    buf[p++] = (float)sn;
    for (int i = 0; i < sn; i++) {
        buf[p++] = sh.pts[i].x; buf[p++] = sh.pts[i].y; buf[p++] = sh.pts[i].z;
    }
    sendto(udp_fd, buf, p * sizeof(float), 0, (struct sockaddr*)&udp_dst, sizeof(udp_dst));
}

static void udp_init()
{
    udp_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (udp_fd < 0) { perror("udp"); return; }
    memset(&udp_dst, 0, sizeof(udp_dst));
    udp_dst.sin_family = AF_INET;
    udp_dst.sin_port = htons(UDP_PORT);
    inet_pton(AF_INET, UDP_IP, &udp_dst.sin_addr);
    std::cout << "[UDP] → " << UDP_IP << ":" << UDP_PORT << std::endl;
}

// ============================================================================
// 事件处理
// ============================================================================
static cv::Ptr<cv::StereoSGBM> sgbm = create_sgbm();

#define DEBUG_STEREO 1
#if DEBUG_STEREO
#define DPRINT(msg) std::cout << msg << std::endl
#define DPRINT2(msg, val) std::cout << msg << val << std::endl
#else
#define DPRINT(msg) ((void)0)
#define DPRINT2(msg, val) ((void)0)
#endif

static void on_pose_updated(EventType)
{
    auto t0 = std::chrono::high_resolution_clock::now();

    if (!stereo_available) { DPRINT("[DBG] stereo off"); return; }

    YOLOv8_pose_result pd; shared_data.getPoseData(pd);
    cv::Mat L, R; shared_data.getStereoFrames(L, R);
    if (L.empty() || R.empty()) { DPRINT("[DBG] no stereo frames"); return; }

    int ow = L.cols, oh = L.rows;
    image_rect_t bb = pd.person_bbox;
    if (bb.left == 0 && bb.right == 0) { DPRINT("[DBG] bbox全0"); return; }

    cv::Rect roi = bbox_to_orig(bb, ow, oh);
    if (roi.width <= 0 || roi.height <= 0) { DPRINT("[DBG] ROI无效"); return; }

    // 下采样
    cv::Mat Lr = L(roi), Rr = R(roi);
    cv::Mat Lds, Rds;
    cv::resize(Lr, Lds, cv::Size(Lr.cols * stereo_calib.ds_scale, Lr.rows * stereo_calib.ds_scale));
    cv::resize(Rr, Rds, cv::Size(Rr.cols * stereo_calib.ds_scale, Rr.rows * stereo_calib.ds_scale));

    // SGBM
    cv::Mat disp; sgbm->compute(Lds, Rds, disp);
    cv::Rect v(NUM_DISPARITIES, 0, disp.cols - NUM_DISPARITIES, disp.rows);
    disp = disp(v); Lds = Lds(v); Rds = Rds(v);

    // 视差 → 深度
    cv::Mat d32; disp.convertTo(d32, CV_32F, 1.0 / 16.0);
    cv::Mat mask = d32 > 0; d32.setTo(0, ~mask);
    cv::medianBlur(d32, d32, 5);

    double fx = stereo_calib.fx * stereo_calib.ds_scale;
    double bl = stereo_calib.baseline;
    double fy = stereo_calib.K1.at<double>(1, 1) * stereo_calib.ds_scale;
    double cx = stereo_calib.K1.at<double>(0, 2) * stereo_calib.ds_scale;
    double cy = stereo_calib.K1.at<double>(1, 2) * stereo_calib.ds_scale;

    cv::Mat depth(d32.size(), CV_32F, cv::Scalar(0));
    for (int y = 0; y < d32.rows; y++)
        for (int x = 0; x < d32.cols; x++) {
            float d = d32.at<float>(y, x);
            if (d > 1e-6f) depth.at<float>(y, x) = (float)(fx * bl / d);
        }
    cv::Mat dv = (depth > DEPTH_MIN) & (depth < DEPTH_MAX); depth.setTo(0, ~dv);
    // DPRINT2("[DBG] SGBM time=", std::chrono::duration_cast<std::chrono::milliseconds>(
        // std::chrono::high_resolution_clock::now() - t0).count() << "ms");

    // 深度着色
    cv::Mat dc; depth.copyTo(dc); dc.setTo(DEPTH_MIN, dc == 0);
    cv::normalize(dc, dc, 0, 255, cv::NORM_MINMAX, CV_8U);
    cv::applyColorMap(dc, dc, cv::COLORMAP_JET);
    dc.setTo(cv::Scalar(0, 0, 0), depth == 0);

    // ================================================================
    // 关键点映射
    // ================================================================
    auto t_m = std::chrono::high_resolution_clock::now();
    float sx = (float)ow / 640.0f, sy = (float)oh / 640.0f;
    auto kp2ds = [&](int i) -> cv::Point2f {
        return cv::Point2f(
            (pd.result[0].keypoints[i][0] * sx - roi.x) * stereo_calib.ds_scale - NUM_DISPARITIES,
            (pd.result[0].keypoints[i][1] * sy - roi.y) * stereo_calib.ds_scale);
    };

    cv::Point2f nd = kp2ds(0), le = kp2ds(1), re = kp2ds(2);
    cv::Point2f ls = kp2ds(5), rs = kp2ds(6);
    // ---- 脸部 ----
    FaceResult fa = fitFacePlane(depth, nd, le, re, fx, fy, cx, cy);

    // ---- 肩膀 ----
    ShoulderResult sh = fitShoulderLine(depth, ls, rs, fx, fy, cx, cy);

    // ================================================================
    // 姿态评估（仅在 face 和 shoulder 都有效时）
    // ================================================================
    if (fa.valid && sh.valid && !sh.pts.empty()) {
        float sh_w = sh.width_3d;
        if (sh_w < 50.0f) sh_w = 50.0f;

        cv::Point3f sho_mid(
            (sh.pts.front().x + sh.pts.back().x) * 0.5f,
            (sh.pts.front().y + sh.pts.back().y) * 0.5f,
            (sh.pts.front().z + sh.pts.back().z) * 0.5f);

        // 头前伸率: >0 = 头比肩更前(靠近相机)
        float head_forward_ratio = (sho_mid.z - fa.center[2]) / sh_w;

        // 圆肩率 EMA 平滑
        static float round_ema = 0;
        float round_raw = sh.roundness / sh_w;
        if (round_ema == 0) round_ema = round_raw;
        else round_ema = round_ema * 0.6f + round_raw * 0.4f;
        float roundness_ratio = round_ema;

        // ---- 基线校准 (从 SharedData 读取, 由 UI 校准界面设定) ----
        const PostureCalibData& calib = shared_data.getPostureCalib();
        static bool calib_printed = false;
        if (calib.valid) {
            if (!calib_printed) {
                printf("[姿态校准] 已加载: head_r=%.3f round_r=%.3f fa=%.1f sh_a=%.1f sh_w=%.0f\n",
                       calib.head_forward_ratio, calib.roundness_ratio,
                       calib.face_angle, calib.shoulder_angle, calib.shoulder_width);
                calib_printed = true;
            }
            float d_head  = head_forward_ratio - calib.head_forward_ratio;
            float d_round = roundness_ratio    - calib.roundness_ratio;
            float d_angle = sh.angle           - calib.shoulder_angle;
            float d_fa    = fa.angle           - calib.face_angle;

            // 使用校准值的绝对值作为阈值基准, 避免校准零值导致误判
            float base_h = std::max(fabsf(calib.head_forward_ratio), 0.03f);
            float base_r = std::max(fabsf(calib.roundness_ratio), 0.03f);
            float base_a = std::max(fabsf(calib.shoulder_angle), 5.0f);

            bool bad_head  = d_head  > base_h * 2.0f;   // 超出基线2倍
            bool bad_round = d_round > base_r * 1.5f;
            bool bad_angle = std::abs(d_angle) > std::max(base_a * 1.5f, 10.0f);

            printf("[姿态] 偏离: head=%.3f(%.1f%%) round=%.3f(%.1f%%) angle=%.1f°",
                   d_head, 100*d_head/base_h, d_round, 100*d_round/base_r, d_angle);
            printf("  %s%s%s\n",
                   bad_head ? "头前伸! " : "", bad_round ? "圆肩! " : "",
                   bad_angle ? "高低肩! " : "");

            // ---- 滑动窗口 (8帧) + 冷却 (30s) 坐姿报警 ----
            static int s_win[8] = {0}, s_win_idx = 0;
            static int s_cooldown = 0;
            bool problem = bad_head || bad_round || bad_angle;

            if (s_cooldown > 0) { s_cooldown--; goto skip_pose_check; }

            s_win[s_win_idx] = problem ? 1 : 0;
            s_win_idx = (s_win_idx + 1) % 8;

            int cnt = 0;
            for (int i = 0; i < 8; i++) cnt += s_win[i];

            if (cnt >= 5) {
                printf("[姿态] ⚠ 坐姿问题持续触发! 弹窗报警 (%d/8)\n", cnt);
                memset(s_win, 0, sizeof(s_win));
                s_cooldown = 30 * 5; // 冷却 30s (约5fps × 30)
                s_win_idx = 0;
                // LVGL 弹窗
                lv_async_call([](void*) {
                    lv_obj_t* img = lv_image_create(lv_layer_top());
                    lv_image_set_src(img, "A:assets/error_pose.png");
                    lv_obj_set_size(img, 300, 400);
                    lv_obj_center(img);
                    lv_obj_add_flag(img, LV_OBJ_FLAG_CLICKABLE);
                    lv_timer_t* t = lv_timer_create([](lv_timer_t* tm) {
                        lv_obj_del((lv_obj_t*)lv_timer_get_user_data(tm));
                    }, 6000, img);
                    lv_timer_set_repeat_count(t, 1);
                }, nullptr);
            }
        }
    }

skip_pose_check:
    // ---- UDP ----
    udp_send(fa, sh);

    // ---- 可视化 ----
    auto dot = [&](cv::Point2f p) {
        if (p.x >= 0 && p.y >= 0 && p.x < depth.cols && p.y < depth.rows)
            cv::circle(dc, cv::Point((int)p.x, (int)p.y), 3, cv::Scalar(0, 255, 255), -1);
    };
    dot(nd); dot(le); dot(re); dot(ls); dot(rs);

    for (size_t i = 1; i < sh.pts.size(); i++) {
        auto &a = sh.pts[i-1], &b = sh.pts[i];
        float az = std::max(a.z, 1.0f), bz = std::max(b.z, 1.0f);
        cv::line(dc, cv::Point(cx + a.x * fx / az, cy + a.y * fy / az),
                 cv::Point(cx + b.x * fx / bz, cy + b.y * fy / bz),
                 cv::Scalar(0, 255, 0), 1);
    }

    // ui_camera_show.ui_camera_show(dc);
    udp_send_image(dc);   // 网络发送到电脑

    DPRINT2("[DBG] 建模耗时=", std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::high_resolution_clock::now() - t_m).count() << "ms");
}

// ============================================================================
// 初始化
// ============================================================================
void stereo_pose_process_init(void)
{
    udp_init();
    Event_bus.subscribe(EventType::AI_POSE_UPDATED, on_pose_updated);
    std::cout << "[Stereo] subscribed to AI_POSE_UPDATED" << std::endl;
}
