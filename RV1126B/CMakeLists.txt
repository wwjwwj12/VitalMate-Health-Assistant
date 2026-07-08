
cmake_minimum_required(VERSION 3.10)
project(test1)
# ============ 头文件路径 ============
# include_directories(
#     ${OPENCV_INCLUDE_PATH}
# )
# ============ 库文件路径 ============
# 在 CMakeLists.txt 中添加
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
link_directories(
     /usr/lib/aarch64-linux-gnu
     )

# ============ 添加子模块 ============
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/3rdparty/ 3rdparty.out)#第三方库,生成各种库的全局路径，让各个子模块找到
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/modules/utils/ utils.out)#通用库静态库生成
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/modules/ai ai.out)#ai子模块
add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/modules/lvgl lvgl.out)#lvgl子模块
# ============ 可执行文件 ============
file(GLOB SRC ./app/utils/*.cc ./app/ai/*.cc ./app/ui/*.cc ./app/business/*.cc ./app/data/*.cc ./app/ble/*.cc ./app/llm/*.cc ./app/asr/*.cc ./app/main.cc)
add_executable(test1 ${SRC})

# 添加库搜索路径
target_include_directories(test1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/utils)
target_include_directories(test1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/ai)
target_include_directories(test1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/ui)
target_include_directories(test1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/business)
target_include_directories(test1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/data)
target_include_directories(test1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/ble)
target_include_directories(test1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/llm)
target_include_directories(test1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app/asr)
target_include_directories(test1 PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/app)

# BLE: dbus-1 + atomic + systemd
find_package(PkgConfig QUIET)
if(PKG_CONFIG_FOUND)
    pkg_check_modules(DBUS REQUIRED dbus-1)
    target_include_directories(test1 PRIVATE ${DBUS_INCLUDE_DIRS})
    target_link_libraries(test1 ${DBUS_LIBRARIES} atomic systemd)
endif()

# 只链接基础模块
target_link_libraries(test1
    ai_model
    lvgl_module
)

install(TARGETS ${PROJECT_NAME} DESTINATION ${CMAKE_CURRENT_SOURCE_DIR}/install)



