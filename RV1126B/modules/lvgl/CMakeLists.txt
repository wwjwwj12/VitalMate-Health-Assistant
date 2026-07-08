cmake_minimum_required(VERSION 3.10)
project(lvgl_module)

set(CMAKE_C_STANDARD 99)#C99 # lvgl officially support C99 and above
set(CMAKE_CXX_STANDARD 17)#C17
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(DRM_INCLUDE_DIR ${CMAKE_SYSROOT}/usr/include/libdrm)
# set(EXECUTABLE_OUTPUT_PATH ${PROJECT_SOURCE_DIR}/bin)


set(RGA_PATH /home/wwj/linux/rv1126b/app/yolov8_test/3rdparty/librga)
set(LIBRGA ${RGA_PATH}/lib/librga.so )
set(LIBRGA_INCLUDES ${RGA_PATH}/include )

add_subdirectory(lvgl)
target_include_directories(lvgl PUBLIC ${LIBRGA_INCLUDES} ${PROJECT_SOURCE_DIR}  ${DRM_INCLUDE_DIR})


add_subdirectory(ui)

add_library(lvgl_module STATIC lvgl_manager.cc wifi_manager.cc health_screen.cc calibration_screen.cc ai_health_screen.cc health_profile_screen.cc )
target_include_directories(lvgl_module PUBLIC ${PROJECT_SOURCE_DIR} ${DRM_INCLUDE_DIR} ${PROJECT_SOURCE_DIR}/ui ${CMAKE_SYSROOT}/usr/include/opencv4 ${CMAKE_CURRENT_SOURCE_DIR}/../app ${CMAKE_CURRENT_SOURCE_DIR}/../app/business)



message(STATUS "${CMAKE_CURRENT_LIST_DIR}/lvgl/tests/FindLibDRM.cmake")
include(${CMAKE_CURRENT_LIST_DIR}/lvgl/tests/FindLibDRM.cmake)
include_directories(${Libdrm_INCLUDE_DIRS})


target_link_libraries(lvgl_module 
ui 
lvgl 
lvgl::thorvg 
${Libdrm_LIBRARIES} 
${LIBRGA} 
m 
pthread)

# SET(SOURCES screens/ui_Screen1.c
#     screens/ui_Screen2.c
#     ui.c
#     components/ui_comp_hook.c
#     ui_helpers.c
#     ui_events.c
#     fonts/ui_font_Font1.c)
# add_library(ui ${SOURCES})
# # 添加头文件路径
# target_include_directories(ui PUBLIC
#     ${CMAKE_CURRENT_SOURCE_DIR}/..       # 上层目录（lv_conf.h 在这里）
# )

