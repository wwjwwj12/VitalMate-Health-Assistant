cmake_minimum_required(VERSION 3.15)
project(utils)

# ============ fileutils ============
add_library(fileutils STATIC
    file_utils.c
)
target_include_directories(fileutils PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)
# ============ imagedrawing ============
add_library(imagedrawing STATIC
    image_drawing.c
)
target_include_directories(imagedrawing PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
)


# ============ imageutils ============
add_library(imageutils STATIC
    image_utils.c
)
target_include_directories(imageutils PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${STB_INCLUDES}           # STB 头文件路径
    ${LIBRGA_INCLUDES}        # RGA 头文件路径
)
target_link_libraries(imageutils
    ${LIBRGA}                 # 链接 RGA 库
)


# ============ JPEG 支持（保留） ============
if (DISABLE_LIBJPEG)#此处的DISABLE_LIBJPEG是cmake的变量
    add_definitions(-DDISABLE_LIBJPEG)#此处的DISABLE_LIBJPEG是代码的宏定义，用于跳过LIBJPEG代码
else()
    target_link_libraries(imageutils
        ${LIBJPEG}
    )
    target_include_directories(imageutils PUBLIC
        ${LIBJPEG_INCLUDES}
    )
endif()

# ============ audioutils ============
add_library(audioutils STATIC
    audio_utils.c
)
target_link_libraries(audioutils
    ${LIBSNDFILE}                 # 链接 RGA 库
)
target_include_directories(audioutils PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${LIBSNDFILE_INCLUDES}
)