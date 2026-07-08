
#include "ai_manager.h"


image_buffer_t cvmat_to_image_buffer(cv::Mat& rgb_mat, const cv::Mat& bgr_mat) {
    if (bgr_mat.type() == CV_8UC3) {
        cv::cvtColor(bgr_mat, rgb_mat, cv::COLOR_BGR2RGB);
    } else {
        rgb_mat = bgr_mat;
    }
    
    image_buffer_t img;
    memset(&img, 0, sizeof(image_buffer_t));
    img.width = rgb_mat.cols;
    img.height = rgb_mat.rows;
    img.width_stride = rgb_mat.step;
    img.height_stride = rgb_mat.rows;
    img.size = rgb_mat.total() * rgb_mat.elemSize();
    img.virt_addr = rgb_mat.data;
    img.fd = 0;
    img.format = IMAGE_FORMAT_RGB888;
    
    return img;
}

