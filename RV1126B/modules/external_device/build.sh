#!/bin/bash
# 进入 build 目录
mkdir -p build && cd build

# 直接运行 cmake（所有参数在这里定义）
cmake .. \
    -DCMAKE_TOOLCHAIN_FILE=${SCRIPT_DIR}aarch64-none-linux-gnu.cmake

# 编译
make -j4  
# make install

# cmake -B ../build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
# 推送到开发板

 sshpass -p 'elf' scp  ./ware_test elf@192.168.0.232:/home/elf/rv1126B/app_studing/install