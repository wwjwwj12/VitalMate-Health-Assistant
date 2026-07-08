# modules/ai/CMakeLists.txt
cmake_minimum_required(VERSION 3.10)
project(ai_model)

# ============ OpenCV 配置 ============
# 头文件路径
set(OPENCV_INCLUDE_PATH ${CMAKE_SYSROOT}/usr/include/opencv4)
# OpenCV 库列表
set(OPENCV_LIBS
    opencv_core
    opencv_imgproc
    opencv_imgcodecs
    opencv_videoio
    opencv_highgui
    opencv_calib3d
    ${CMAKE_SYSROOT}/usr/lib/lapack/liblapack.so.3
    ${CMAKE_SYSROOT}/usr/lib/blas/libblas.so.3
    ${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu/libstdc++.so.6
)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/yolov8n)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/yolov8_pose)
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/whisper)

aux_source_directory(${CMAKE_CURRENT_SOURCE_DIR}/src SRC)
# ============ 创建静态库（必须先于 target_link_libraries） ============
add_library(${PROJECT_NAME} STATIC
${SRC}
)



# ============ 头文件路径 ============
target_include_directories(${PROJECT_NAME}
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${OPENCV_INCLUDE_PATH}#opencv     
)



link_directories(
    /usr/lib/aarch64-linux-gnu
     )

# 链接库
target_link_libraries(${PROJECT_NAME}
    PUBLIC
    ${OPENCV_LIBS}
    rknn_yolov8_pose
    rknn_yolov8
    rknn_whisper
)



