#!/bin/sh
# 全志 T113 三进程智能语音歌词蓝牙音箱一键初始化与守护启动脚本
# 用法: /tmp/xiaozhi-test/start_xiaozhi.sh [start|stop|restart|status|logs|start-ai|stop-ai|recover-ai]

APP_DIR="${APP_DIR:-/tmp/xiaozhi-test}"
export LD_LIBRARY_PATH="/tmp/lib:/usr/lib:${LD_LIBRARY_PATH}"

init_hw() {
    # 1. 初始化 GPIO34 功放使能引脚 (默认置 1 关闭静音防上电冲击)
    if [ ! -d /sys/class/gpio/gpio34 ]; then
        echo 34 > /sys/class/gpio/export 2>/dev/null
        sleep 1
    fi
    if [ -d /sys/class/gpio/gpio34 ]; then
        echo out > /sys/class/gpio/gpio34/direction 2>/dev/null
        echo 1   > /sys/class/gpio/gpio34/value 2>/dev/null
    fi

    # 2. 确保屏幕背光开启
    if [ -w /sys/class/backlight/backlight/brightness ]; then
        cur_bri=$(cat /sys/class/backlight/backlight/brightness 2>/dev/null)
        if [ -z "$cur_bri" ] || [ "$cur_bri" -lt 30 ] 2>/dev/null; then
            echo 140 > /sys/class/backlight/backlight/brightness 2>/dev/null
        fi
    fi

    # 3. 若 wlan0 已关联热点但未跑 udhcpc 拿到 IP，主动补发一次 DHCP 请求；同时关闭 WiFi 省电降低语音包 RTT 抖动
    if ifconfig wlan0 >/dev/null 2>&1; then
        if ! ifconfig wlan0 2>/dev/null | grep -q "inet addr:"; then
            udhcpc -i wlan0 -t 5 -T 2 -A 5 -q -b >/dev/null 2>&1 &
        fi
        iw dev wlan0 set power_save off >/dev/null 2>&1 || iwconfig wlan0 power off >/dev/null 2>&1 || true
    fi

    if [ -f /usr/bin/rtk_hciattach ]; then
        chmod 755 /usr/bin/rtk_hciattach 2>/dev/null
    fi

    # 4. T113 无散热片，TTS/放歌时 CPU 会冲到 90°C 以上；限制最高频降低热峰值
    for f in /sys/devices/system/cpu/cpu*/cpufreq/scaling_max_freq; do
        [ -w "$f" ] && echo 720000 > "$f" 2>/dev/null
    done
    echo "[start_xiaozhi] CPU max freq: $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq 2>/dev/null)"

    # 5. 板载单麦远场增益校准：
    # 实测板载唯一物理麦克风接在 MIC3 (ADC3, 3通道采集的第2通道)，ADC1/ADC2 为悬空/回采通道。
    # 开启 MIC3 差分输入 + 31dB 模拟增益 + ADC3 数字增益 200 (+30dB)，关闭悬空 MIC1/MIC2 Boost 防串扰。
    # 保持三路 ADC 同步输出，避免三通道 PCM 只收到 1/3 的帧。
    amixer -D hw:audiocodec cset name="ADC1 Input LINEINL Switch" on >/dev/null 2>&1
    amixer -D hw:audiocodec cset name="ADC2 Input LINEINR Switch" on >/dev/null 2>&1
    amixer -D hw:audiocodec cset name="ADC1 Input MIC1 Boost Switch" off >/dev/null 2>&1
    amixer -D hw:audiocodec cset name="ADC2 Input MIC2 Boost Switch" off >/dev/null 2>&1
    amixer -D hw:audiocodec cset name="MIC3 Input Select" 0 >/dev/null 2>&1
    amixer -D hw:audiocodec cset name="MIC3 gain volume" 31 >/dev/null 2>&1
    amixer -D hw:audiocodec cset name="ADC3 Input MIC3 Boost Switch" on >/dev/null 2>&1
    amixer -D hw:audiocodec cset name="ADC3 volume" 200 >/dev/null 2>&1

    # 5.1 守护 ADC3 远场增益：A2DP/通话路由切换时 codec 可能重初始化把增益打回默认值 160
    if [ -f /tmp/xiaozhi_adc_gain.pid ] && kill -0 "$(cat /tmp/xiaozhi_adc_gain.pid)" 2>/dev/null; then
        :
    else
        (
            while true; do
                amixer -D hw:audiocodec cset name="MIC3 Input Select" 0 >/dev/null 2>&1
                amixer -D hw:audiocodec cset name="MIC3 gain volume" 31 >/dev/null 2>&1
                amixer -D hw:audiocodec cset name="ADC3 Input MIC3 Boost Switch" on >/dev/null 2>&1
                amixer -D hw:audiocodec cset name="ADC3 volume" 200 >/dev/null 2>&1
                sleep 5
            done
        ) >/dev/null 2>&1 &
        echo $! > /tmp/xiaozhi_adc_gain.pid
    fi
}

owned_pid() {
    for pid in $(pidof "$1"); do
        if [ "$(readlink "/proc/$pid/exe")" = "$APP_DIR/$1" ]; then
            echo "$pid"
            return 0
        fi
    done
    return 1
}

stop_ai() {
    for name in ai_guard app_ai; do
        pid=$(owned_pid "$name") || continue
        kill -TERM "$pid" 2>/dev/null || true
        for i in 1 2 3 4 5; do
            [ "$(readlink "/proc/$pid/exe")" = "$APP_DIR/$name" ] || break
            sleep 1
        done
        if [ "$(readlink "/proc/$pid/exe")" = "$APP_DIR/$name" ]; then
            echo "Failed to stop $name" >&2
            return 1
        fi
    done
}

start_ai() {
    owned_pid ai_guard >/dev/null && return 0
    if pidof app_ai >/dev/null || pidof duplex_sim >/dev/null; then
        echo "AI already running" >&2
        return 1
    fi
    [ -x "$APP_DIR/ai_guard" ] && [ -x "$APP_DIR/app_ai" ] || return 1
    # A cold T113 without RTC starts in 1970. Keep TLS verification enabled
    # while the existing activation loop retries after network time sync.
    if [ "$(date +%Y)" -lt 2024 ] && command -v ntpd >/dev/null && ! pidof ntpd >/dev/null; then
        (trap '' HUP; ntpd -nq -p "${XZ_NTP_SERVER:-ntp.aliyun.com}" </dev/null >/tmp/xz-ntp.log 2>&1 &)
    fi
    (cd "$APP_DIR" || exit 1
     trap '' HUP
     ./ai_guard /tmp/app_ai.log </dev/null >/tmp/ai_guard.log 2>&1 &)
}

stop_all() {
    stop_ai || return 1
    echo "[start_xiaozhi] 正在停止应用进程 (保留底层 hci0 / rtk_hciattach 不断连)..."
    killall demo app_ai app_bt 2>/dev/null
    sleep 1
    # 旧进程若卡在 ALSA ioctl / DRM 等待里，SIGTERM 可能不生效；不补 SIGKILL 会留下
    # 两个 app_bt 同时抢 A2DP 和内存，app_ai 启动时就会被 OOM 杀掉。
    killall -9 demo app_ai app_bt 2>/dev/null
    sleep 1
    if [ -f /tmp/xiaozhi_adc_gain.pid ]; then
        kill "$(cat /tmp/xiaozhi_adc_gain.pid)" 2>/dev/null
        rm -f /tmp/xiaozhi_adc_gain.pid
    fi
    rm -f /tmp/xz_ui.sock /tmp/xz_ai.sock /tmp/xz_bt.sock
}

start_all() {
    stop_all || return 1
    init_hw

    # hci0 存在时 bluetoothd 仍可能已经退出。让底层服务在 ADB 会话关闭后继续运行。
    if [ ! -d /sys/class/bluetooth/hci0 ]; then
        echo "[start_xiaozhi] 初始化蓝牙控制器 (hciattach)..."
        ( trap '' HUP; /etc/bluetooth/bt_init.sh start </dev/null >/tmp/bt_init.log 2>&1 )
    fi
    if [ -d /sys/class/bluetooth/hci0 ] && ! pidof bluetoothd >/dev/null 2>&1; then
        echo "[start_xiaozhi] 启动 BlueZ..."
        ( trap '' HUP; /etc/bluetooth/bluetoothd start </dev/null >>/tmp/bt_init.log 2>&1 )
        sleep 1
    fi
    if [ ! -d /sys/class/bluetooth/hci0 ] || ! pidof bluetoothd >/dev/null 2>&1; then
        echo "[start_xiaozhi] 蓝牙未就绪，请检查 /tmp/bt_init.log" >&2
    fi

    # 板端 init 可能从 model.sqsh 解出旧热词表，这里用随包发布的版本强制覆盖
    mkdir -p /tmp/model
    if [ -f "${APP_DIR}/keywords.txt" ]; then
        cp -f "${APP_DIR}/keywords.txt" /tmp/model/keywords.txt
    fi
    # 专用 KWS 模型（microWakeWord INT8 TFLite，约 62KB）
    if [ -f "${APP_DIR}/kws.tflite" ]; then
        cp -f "${APP_DIR}/kws.tflite" /tmp/model/kws.tflite
    fi
    # Silero VAD 模型（云端对话的端点检测，约 305KB）
    if [ -f "${APP_DIR}/silero.ncnn.param" ] && [ -f "${APP_DIR}/silero.ncnn.bin" ]; then
        cp -f "${APP_DIR}/silero.ncnn.param" /tmp/model/silero.ncnn.param
        cp -f "${APP_DIR}/silero.ncnn.bin"   /tmp/model/silero.ncnn.bin
    fi

    echo "[start_xiaozhi] 启动三进程 (app_bt -> app_ai -> demo)..."
    if [ -x "${APP_DIR}/app_bt" ]; then
        ( trap '' HUP; LD_LIBRARY_PATH="/tmp/lib:/usr/lib" "${APP_DIR}/app_bt" </dev/null >/tmp/app_bt.log 2>&1 & )
    else
        echo "[start_xiaozhi] 缺少 ${APP_DIR}/app_bt"
    fi
    start_ai || echo "[start_xiaozhi] AI 启动失败" >&2
    if [ -x "${APP_DIR}/demo" ]; then
        ( trap '' HUP; LD_LIBRARY_PATH="/tmp/lib:/usr/lib" "${APP_DIR}/demo" </dev/null >/tmp/demo.log 2>&1 & )
    else
        echo "[start_xiaozhi] 缺少 ${APP_DIR}/demo"
    fi
    sleep 2
    status_all
}

status_all() {
    echo "=== 运行进程状态 ==="
    tail -n 4 /tmp/ai_guard.log 2>/dev/null
    ps | grep -E "ai_guard|app_bt|app_ai|demo|bluetoothd|bluealsa|hciattach|wpa_supplicant" | grep -v grep
    echo "=== WiFi wlan0 状态 ==="
    ifconfig wlan0 2>/dev/null | grep -E "UP|inet " || true
    echo "=== 蓝牙控制器状态 ==="
    hciconfig -a 2>/dev/null || true
    echo "=== Unix IPC 端点 ==="
    ls -l /tmp/xz_*.sock 2>/dev/null
}

logs_all() {
    for f in /tmp/ai_guard.log /tmp/app_bt.log /tmp/btmg.log /tmp/demo.log /tmp/app_ai.log; do
        if [ -f "$f" ]; then
            echo "=== $f (last 30 lines) ==="
            tail -n 30 "$f"
        fi
    done
}

case "${1:-start}" in
    start-ai) start_ai ;;
    stop-ai) stop_ai ;;
    recover-ai) stop_ai && start_ai ;;
    start)   start_all ;;
    stop)    stop_all ;;
    restart) start_all ;;
    status)  status_all ;;
    logs)    logs_all ;;
    *)       echo "Usage: $0 {start|stop|restart|status|logs|start-ai|stop-ai|recover-ai}" ; exit 1 ;;
esac
