
cmake_minimum_required(VERSION 3.10)
project(extern_device)

# ============ 头文件路径 ============
# include_directories(
#     ${OPENCV_INCLUDE_PATH}
# )
# ============ 库文件路径 ============
link_directories(
     /usr/lib/aarch64-linux-gnu
     )
# ============ 可执行文件 ============

add_executable(ware_test ./uart.cc ./ware_radar/ware_radar.cc)

# 添加库搜索路径
target_include_directories(ware_test PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/ware_radar)







