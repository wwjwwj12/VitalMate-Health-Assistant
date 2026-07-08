# 设置系统名称和处理器
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)

set(TOOL_PATH /home/wwj/linux/rv1126b/work/ELF-RV1126B-linux-source/prebuilts/gcc/linux-x86/aarch64/gcc-arm-10.3-2021.07-x86_64-aarch64-none-linux-gnu)
# set(TOOL_PATH /home/wwj/linux/rv1126b/work/ELF-RV1126B-linux-source/prebuilts/gcc/linux-x86/aarch64/gcc-arm-15.2-x86_64-aarch64-none-linux-gnu)
# 指定交叉编译器
set(CMAKE_C_COMPILER ${TOOL_PATH}/bin/aarch64-none-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER ${TOOL_PATH}/bin/aarch64-none-linux-gnu-g++)


# # 启用 sysroot（关键！）
 set(CMAKE_SYSROOT /home/wwj/linux/rv1126b/rv1126b_rootfs)
# set(CMAKE_EXE_LINKER_FLAGS "${CMAKE_EXE_LINKER_FLAGS} \
#     -L${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu \
#     -Wl,-rpath-link=${CMAKE_SYSROOT}/usr/lib/aarch64-linux-gnu")

set(CMAKE_FIND_ROOT_PATH ${CMAKE_SYSROOT})

# 查找模式
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)