#ifndef _STEREO_CALIB_H_
#define _STEREO_CALIB_H_

#include <opencv2/opencv.hpp>
#include <vector>
#include <string>
#include <fstream>
#include <cstdint>
#include <iostream>

// ============================================================================
// 标定数据：从 calib_bin/*.bin 加载
// ============================================================================

struct StereoCalib {
    cv::Mat K1;          // 左相机内参 3×3 float64
    cv::Mat K2;          // 右相机内参 3×3 float64
    cv::Mat D1;          // 左畸变系数 1×5 float64
    cv::Mat D2;          // 右畸变系数 1×5 float64
    cv::Mat R;           // 旋转矩阵 3×3 float64
    cv::Mat T;           // 平移向量 3×1 float64
    cv::Mat map1_l;      // 左校正映射 (H×W float32)
    cv::Mat map2_l;
    cv::Mat map1_r;      // 右校正映射
    cv::Mat map2_r;
    int width;           // 原始图像宽
    int height;          // 原始图像高

    // 下采样参数
    double ds_scale = 1.0 / 3.0;
    int ds_width = 640;
    int ds_height = 360;

    // 焦距和基线（单位 mm，load 时从 K1/T 计算）
    double fx = 0;
    double baseline = 0;

    bool loaded = false;

    // ---- 加载单个 .bin → cv::Mat ----
    static cv::Mat loadBin(const std::string &path) {
        std::ifstream f(path, std::ios::binary);
        if (!f) {
            std::cerr << "[Calib] open failed: " << path << std::endl;
            return cv::Mat();
        }

        uint8_t ndim;
        f.read((char*)&ndim, 1);
        std::vector<int> shape(ndim);
        for (uint8_t i = 0; i < ndim; i++) {
            int32_t s;
            f.read((char*)&s, 4);
            shape[i] = s;
        }

        // read null-terminated dtype
        std::string dtype;
        char c;
        while (f.read(&c, 1) && c != '\0') dtype += c;

        // read raw data
        size_t total = 1;
        for (int s : shape) total *= s;
        size_t bytes = total;

        int cv_type = CV_32F;
        if (dtype == "<f8" || dtype == "float64" || dtype == ">f8") {
            cv_type = CV_64F;
            bytes *= 8;
        } else if (dtype == "<f4" || dtype == "float32") {
            cv_type = CV_32F;
            bytes *= 4;
        } else if (dtype == "<i4" || dtype == "int32") {
            cv_type = CV_32S;
            bytes *= 4;
        }

        std::vector<uint8_t> raw(bytes);
        f.read((char*)raw.data(), bytes);

        if (ndim == 1 && shape[0] <= 16) {
            // 小一维矩阵, 按行向量处理
            cv::Mat m(shape[0], 1, cv_type, raw.data());
            return m.clone().reshape(1, 1);
        }
        if (ndim == 1) {
            cv::Mat m(shape[0], 1, cv_type, raw.data());
            return m.clone();
        }
        if (ndim == 2) {
            cv::Mat m(shape[0], shape[1], cv_type, raw.data());
            return m.clone();
        }
        if (ndim == 3 && shape[0] == 1) {
            cv::Mat m(shape[1], shape[2], cv_type, raw.data());
            return m.clone();
        }

        return cv::Mat();
    }

    bool load(const std::string &dir = "calib_bin") {
    K1  = loadBin(dir + "/K1.bin");
    K2  = loadBin(dir + "/K2.bin");
    D1  = loadBin(dir + "/D1.bin");
    D2  = loadBin(dir + "/D2.bin");
    R   = loadBin(dir + "/R.bin");
    T   = loadBin(dir + "/T.bin");
    map1_l = loadBin(dir + "/map1_l.bin");
    map2_l = loadBin(dir + "/map2_l.bin");
    map1_r = loadBin(dir + "/map1_r.bin");
    map2_r = loadBin(dir + "/map2_r.bin");

    if (map1_l.empty() || map2_l.empty() || map1_r.empty() || map2_r.empty()) {
        std::cerr << "[Calib] missing remap files" << std::endl;
        return false;
    }

    height = map1_l.rows;
    width  = map1_l.cols;
    ds_width  = (int)(width  * ds_scale);
    ds_height = (int)(height * ds_scale);

    // ========== 添加这两行 ==========
    if (!K1.empty()) fx = K1.at<double>(0, 0);
    if (!T.empty())  baseline = cv::norm(T);
    // ================================

    loaded = true;
    std::cout << "[Calib] loaded: " << width << "×" << height
              << " → ds=" << ds_width << "×" << ds_height << std::endl;
    std::cout << "[Calib] fx=" << fx << ", baseline=" << baseline << std::endl;  // 调试输出
    return true;
}
};

#endif
