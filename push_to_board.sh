#!/bin/bash
# Ubuntu 主机一键交叉编译、裁剪、全量推送并启动三进程
# 注意：Tina Linux 板端旧版 adbd 不透传退出码 (adb shell 恒返回 0)，必须用输出字符串判断文件是否存在！
set -e

cd "$(dirname "$0")"
STRIP="/home/book/Desktop/toolchain-sunxi-glibc-gcc-830/toolchain/bin/arm-openwrt-linux-strip"

echo "[1/4] 增量交叉编译 T113 三进程..."
./build.sh -t113
# app_ai 已由 build.sh 处理。重复推送时保留上次链接产生的符号文件。
for elf in build/app_ai/ai_guard build/app/demo build/app_bt/app_bt; do
    bash tools/strip_t113.sh "$STRIP" "$elf" --strip-unneeded
done

echo "[2/4] 检查并推送板端 /tmp 运行库与唤醒模型..."
adb shell "mkdir -p /tmp/lib /tmp/model /tmp/xiaozhi-test"

HAS_LIB=$(adb shell "[ -f /tmp/lib/libsherpa-ncnn-vad.so ] && echo YES" | tr -d '\r\n')
if [ "$HAS_LIB" != "YES" ]; then
    echo "  -> 正在推送 Silero VAD 动态库到 /tmp/lib/ ..."
    adb push platform/t113/lib/libsherpa-ncnn-vad.so /tmp/lib/
else
    echo "  -> /tmp/lib VAD 动态库已存在，跳过重复推送"
fi

echo "  -> 推送专用 KWS 模型与 Silero VAD 模型到 /tmp/model/ ..."
adb push app_ai/model/kws.tflite /tmp/model/kws.tflite
adb push app_ai/model/silero.ncnn.param /tmp/model/silero.ncnn.param
adb push app_ai/model/silero.ncnn.bin /tmp/model/silero.ncnn.bin
# 启动脚本会再次用这份覆盖，防止板端 init 从 model.sqsh 解出旧热词表
adb push app_ai/model/keywords.txt /tmp/xiaozhi-test/keywords.txt
adb push app_ai/model/kws.tflite /tmp/xiaozhi-test/kws.tflite
adb push app_ai/model/silero.ncnn.param /tmp/xiaozhi-test/silero.ncnn.param
adb push app_ai/model/silero.ncnn.bin /tmp/xiaozhi-test/silero.ncnn.bin

echo "[3/4] 推送主程序与守护脚本..."
adb push platform/t113/lib/rtk_hciattach /usr/bin/rtk_hciattach
adb push app/res/image/icon_menu_bt_audio.png /usr/res/image/icon_menu_bt_audio.png
adb shell 'if pidof ai_guard >/dev/null; then /tmp/xiaozhi-test/start_xiaozhi.sh stop-ai; fi'
adb push build/app_ai/ai_guard /tmp/xiaozhi-test/ai_guard
adb push build/app/demo /tmp/xiaozhi-test/demo
adb push build/app_ai/app_ai /tmp/xiaozhi-test/app_ai
adb push build/app_bt/app_bt /tmp/xiaozhi-test/app_bt
adb push tools/start_xiaozhi.sh /tmp/xiaozhi-test/start_xiaozhi.sh
adb push tools/diagnose_power.sh /tmp/xiaozhi-test/diagnose_power.sh

echo "[4/4] 赋权并启动三进程..."
adb shell "chmod 755 /tmp/xiaozhi-test/ai_guard /usr/bin/rtk_hciattach /tmp/xiaozhi-test/demo /tmp/xiaozhi-test/app_ai /tmp/xiaozhi-test/app_bt /tmp/xiaozhi-test/start_xiaozhi.sh /tmp/xiaozhi-test/diagnose_power.sh"
adb shell "/tmp/xiaozhi-test/start_xiaozhi.sh start"
