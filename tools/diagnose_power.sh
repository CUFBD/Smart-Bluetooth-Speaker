#!/bin/sh
# 小智音箱“放歌一段时间后关机/黑屏”定位脚本
# 用法：把本文件放到板子 /tmp 下，执行  sh /tmp/diagnose_power.sh &
# 复现后把 /mnt/UDISK/power_diag.log 拉回来分析。
# 只读采集，不改任何硬件状态。

LOG=/mnt/UDISK/power_diag.log
KMSG=/mnt/UDISK/kmsg.log

if [ -f "$LOG" ] && [ "$(wc -c < "$LOG" 2>/dev/null)" -gt 2097152 ]; then
    mv "$LOG" "$LOG.1"
fi

# 持续把内核日志落到 UDISK，硬重启/看门狗复位后仍能看到最后一段
if [ -f "$KMSG" ]; then
    mv "$KMSG" "$KMSG.1"
fi
(
    n=0
    while IFS= read -r line; do
        printf '%s\n' "$line" >> "$KMSG"
        n=$((n + 1))
        [ $((n % 8)) -eq 0 ] && sync
    done < /dev/kmsg
) &

{
    echo "================ BOOT $(date) ================"
    uname -a
    echo "uptime: $(cat /proc/uptime)"
    echo "cmdline: $(cat /proc/cmdline 2>/dev/null)"
    echo "--- dmesg tail ---"
    dmesg 2>/dev/null | tail -n 300
    echo "--- /var/log/messages tail ---"
    [ -f /var/log/messages ] && tail -n 120 /var/log/messages
    echo "--- app crash.log ---"
    [ -f /mnt/UDISK/crash.log ] && cat /mnt/UDISK/crash.log
    echo "--- demo crash.log ---"
    [ -f /mnt/UDISK/demo-crash.log ] && cat /mnt/UDISK/demo-crash.log
    echo "--- power_supply ---"
    for p in /sys/class/power_supply/*; do
        [ -d "$p" ] && { echo "[$p]"; cat "$p/uevent" 2>/dev/null; }
    done
    echo "--- thermal ---"
    for z in /sys/class/thermal/thermal_zone*; do
        [ -r "$z/temp" ] && echo "$z = $(cat "$z/temp")"
    done
} >> "$LOG" 2>&1

while true; do
    {
        echo "--- $(date '+%F %T') uptime=$(cut -d. -f1 /proc/uptime 2>/dev/null)s load=$(cat /proc/loadavg 2>/dev/null) ---"

        # 温度：T113 过温保护/降频通常先在这里体现
        for z in /sys/class/thermal/thermal_zone*; do
            [ -r "$z/temp" ] && echo "TEMP $z=$(cat "$z/temp")"
        done
        for c in /sys/class/thermal/cooling_device*; do
            [ -r "$c/cur_state" ] && echo "COOLING $c=$(cat "$c/cur_state")/$(cat "$c/max_state" 2>/dev/null)"
        done
        echo "CPUFREQ cur=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2>/dev/null) max=$(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_max_freq 2>/dev/null)"

        # 供电：有 AXP/电池的板子可看到电压、电流、容量；纯 5V 供电则目录为空
        for p in /sys/class/power_supply/*; do
            [ -d "$p" ] && {
                echo "POWER $p"
                cat "$p/uevent" 2>/dev/null
            }
        done

        grep -E 'MemTotal|MemFree|MemAvailable|Cached|SwapFree|Shmem:' /proc/meminfo 2>/dev/null
        echo "TMPFS $(df -h /tmp 2>/dev/null | tail -n 1)"
        ls -l /tmp/app_ai.log /tmp/app_bt.log /tmp/demo.log 2>/dev/null

        # 进程内存，排查 OOM/泄漏（busybox ps 没有 RSS 就只打进程名）
        ps 2>/dev/null | head -n 25
        for n in app_bt app_ai demo; do
            pid=$(pidof "$n" 2>/dev/null | awk '{print $1}')
            if [ -n "$pid" ] && [ -r "/proc/$pid/status" ]; then
                grep -E 'VmRSS|VmSize' "/proc/$pid/status" | sed "s/^/$n /"
            fi
        done

        echo "cpu: $(cat /sys/devices/system/cpu/cpu0/cpufreq/scaling_cur_freq 2>/dev/null)"
        df -h /mnt/UDISK 2>/dev/null | tail -n 1

        # 声卡实际参数：确认放歌时采集是否被拉到 44.1/48k（KWS 失效的常见原因）
        for c in /proc/asound/card*/pcm*p/sub*/hw_params; do
            [ -r "$c" ] && { echo "PCM $c"; cat "$c"; }
        done

        # 三进程最近日志：卡死/重启后仍能从 /mnt/UDISK 看到最后的 KWS/Focus/VAD 状态
        for f in /tmp/app_ai.log /tmp/app_bt.log /tmp/demo.log; do
            [ -f "$f" ] && {
                echo "--- $f tail ---"
                tail -n 20 "$f" 2>/dev/null
            }
        done

        # 内核最后 20 行，抓 OOM/ALSA/BT 驱动报错
        echo "--- dmesg tail ---"
        dmesg 2>/dev/null | tail -n 20
    } >> "$LOG" 2>&1

    # 关键：每次落盘，硬掉电时最多丢最后 15s
    sync
    sleep 15
done
