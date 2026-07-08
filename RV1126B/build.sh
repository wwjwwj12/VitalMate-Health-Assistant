#!/bin/bash
cd /home/wwj/linux/rv1126b/app/yolov8_test
# 进入 build 目录
mkdir -p build && cd build

# 直接运行 cmake（所有参数在这里定义）
cmake .. \
    -DTARGET_SOC=rv1126b \
    -DTARGET_ARCH=aarch64 \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE=${SCRIPT_DIR}toolchain/aarch64-none-linux-gnu.cmake

# 编译
make -j4  
# make install

# cmake -B ./build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
# 推送到开发板
#  sshpass -p'elf' scp ../install/model/yolov8n.rknn elf@192.168.0.232:/home/elf/rv1126B/app_studing/install/model\
# sshpass -p'elf' scp ../install/gif/drink_remind.mp4 elf@192.168.0.232:/home/elf/rv1126B/app_studing/install/assets/gif
#  sshpass -p 'elf' scp  ./test1 elf@192.168.0.232:/home/elf/rv1126B/app_studing/install
#  sshpass -p 'elf' scp  ../install/model/whisper_decoder_base_20s.rknn elf@192.168.0.232:/home/elf/rv1126B/app_studing/install/model
#  sshpass -p 'elf' scp  ../install/model/whisper_encoder_base_20s.rknn elf@192.168.0.232:/home/elf/rv1126B/app_studing/install/model
#   sshpass -p 'elf' scp -r ../calib_bin elf@192.168.0.232:/home/elf/rv1126B/app_studing/
# 配置
PASS="elf"
USER="elf"
IP="192.168.0.232"
REMOTE_DIR="/home/elf/rv1126B/app_studing/install"
APP_NAME="test1"

# 1. 使用 sudo 终止进程
echo ">>> 终止远程进程..."
sshpass -p "${PASS}" ssh ${USER}@${IP} "echo '${PASS}' | sudo -S pkill -f ${APP_NAME} || true"

# 等待进程完全退出
sleep 1

# 2. 传输新文件
echo ">>> 传输文件..."
sshpass -p "${PASS}" scp ./${APP_NAME} ${USER}@${IP}:${REMOTE_DIR}
# sshpass -p "${PASS}" scp ../install/font/noto_20.bin ${USER}@${IP}:${REMOTE_DIR}/assets/font
# sshpass -p "${PASS}" scp ../install/model/mms_tts_eng_encoder_200.rknn ${USER}@${IP}:${REMOTE_DIR}/model
# sshpass -p "${PASS}" scp ../install/model/test_zh.wav ${USER}@${IP}:${REMOTE_DIR}/model
# sshpass -p'elf' scp ../install/model/yolov8n.rknn ${USER}@${IP}:${REMOTE_DIR}/model
# # 3. 启动新进程
# echo ">>> 启动远程进程..."
# sshpass -p "${PASS}" ssh ${USER}@${IP} "cd ${REMOTE_DIR} && ./${APP_NAME} &"

# echo ">>> 部署完成！"