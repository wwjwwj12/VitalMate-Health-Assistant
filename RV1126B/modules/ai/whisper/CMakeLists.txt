cmake_minimum_required(VERSION 3.10)
project(rknn_whisper)

aux_source_directory(${CMAKE_CURRENT_SOURCE_DIR}/src SRC)

# ============ 创建静态库 ============
add_library(${PROJECT_NAME} STATIC
    ${SRC}
)

# ============ 头文件路径 ============
target_include_directories(${PROJECT_NAME}
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${LIBRKNNRT_INCLUDES}
    ${LIBFFTW_INCLUDES}
)

# ============ 链接库 ============
target_link_libraries(${PROJECT_NAME}
    PUBLIC
    ${LIBRKNNRT}
    ${LIBFFTW}
    audioutils

    PRIVATE
    fileutils
)
