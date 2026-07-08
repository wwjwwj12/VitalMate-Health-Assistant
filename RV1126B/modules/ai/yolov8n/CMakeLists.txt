# modules/ai/CMakeLists.txt
cmake_minimum_required(VERSION 3.10)
project(rknn_yolov8)


# ============ 编译选项 ============
if (ENABLE_ASAN)
    message(STATUS "BUILD WITH ADDRESS SANITIZER")
    set(CMAKE_C_FLAGS_DEBUG "${CMAKE_C_FLAGS_DEBUG} -fno-omit-frame-pointer -fsanitize=address")
    set(CMAKE_CXX_FLAGS_DEBUG "${CMAKE_CXX_FLAGS_DEBUG} -fno-omit-frame-pointer -fsanitize=address")
    set(CMAKE_LINKER_FLAGS_DEBUG "${CMAKE_LINKER_FLAGS_DEBUG} -fno-omit-frame-pointer -fsanitize=address")
endif()
# message(STATUS "LIBRKNNRT_INCLUDES:${LIBRKNNRT_INCLUDES}")

aux_source_directory(${CMAKE_CURRENT_SOURCE_DIR}/src SRC1)
# ============ 创建静态库（必须先于 target_link_libraries） ============
add_library(${PROJECT_NAME} STATIC
${SRC1}
)



# ============ 头文件路径 ============
target_include_directories(${PROJECT_NAME}
    PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/include
    ${LIBRKNNRT_INCLUDES} 
)
# ============ 零拷贝宏 ============
target_compile_definitions(${PROJECT_NAME} PRIVATE ZERO_COPY)

# ============ 线程支持 ============
set(THREADS_PREFER_PTHREAD_FLAG ON)
find_package(Threads REQUIRED)


# 链接库
target_link_libraries(${PROJECT_NAME}
    PUBLIC                      # ← 需要传递的
    imageutils                  # 头文件暴露了
    ${LIBRKNNRT}                # 头文件暴露了
    
    PRIVATE                     # ← 不需要传递的
    fileutils                   # 只在内部用
    imagedrawing                # 只在内部用
    Threads::Threads            # 系统库
    dl                          # 系统库

    
)



